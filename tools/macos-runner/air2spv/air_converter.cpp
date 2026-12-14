// AIR (Apple Metal LLVM bitcode) -> SPIR-V. 
//
// Binding model (consumed by the Metal-on-Vulkan layer): descriptor set 0 = vertex stage, 1 = fragment stage;
// buffer(i) -> binding i (read-only storage buffer, Metal struct layout), texture(i) -> binding 32+i,
// sampler(i) -> binding 48+i. Vertex inputs -> Location = attribute index; varyings -> Location = locn;
// render target i -> Location i. Half types are widened to float (vertex formats convert for free).
#include "air_converter.hpp"
#include "context.hpp"
#include "module.hpp"
#include "function.hpp"
#include "instruction.hpp"
#include "metadata.hpp"
#include "type.hpp"
#include "value.hpp"
#include "cast.hpp"
#include "spirv_module.hpp"
#include "cfg_structurizer.hpp"
#include "node_pool.hpp"
#include "node.hpp"
#include "thread_local_allocator.hpp"
#include "GLSL.std.450.h"
#include "SpvBuilder.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

namespace air2spv
{
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

bool split_metallib(const uint8_t *d, size_t n, std::vector<std::pair<const uint8_t *, size_t>> &mods)
{
	// Each function body is a bitcode wrapper: magic 0x0B17C0DE, version, offset, size, cputype.
	for (size_t i = 0; i + 20 <= n; i++)
	{
		if (rd32(d + i) != 0x0B17C0DEu)
			continue;
		uint32_t off = rd32(d + i + 8), sz = rd32(d + i + 12);
		if (i + off + sz > n || sz < 8 || rd32(d + i + off) != 0xDEC04342u)
			continue;
		mods.push_back({ d + i + off, sz });
		i += off + sz - 1;
	}
	if (mods.empty() && n >= 4 && rd32(d) == 0xDEC04342u)
		mods.push_back({ d, n });
	return !mods.empty();
}

bool parse_only(const uint8_t *bc, size_t size, std::string &summary)
{
	LLVMBC::LLVMContext ctx;
	auto *m = LLVMBC::parseIR(ctx, bc, size);
	if (!m)
	{
		summary = "parse failed";
		return false;
	}
	char buf[256];
	summary.clear();
	for (auto *f : *m)
	{
		size_t nbb = 0, ninst = 0;
		for (auto &bb : *f) { nbb++; for (auto &i : bb) { (void)i; ninst++; } }
		snprintf(buf, sizeof buf, "  function %s: %zu blocks, %zu instructions\n", f->getName().c_str(), nbb, ninst);
		summary += buf;
	}
	for (auto it = m->named_metadata_begin(); it != m->named_metadata_end(); ++it)
	{
		snprintf(buf, sizeof buf, "  !%s\n", it->first.c_str());
		summary += buf;
	}
	return true;
}

using namespace LLVMBC;
using dxil_spv::CFGNode;
using dxil_spv::Operation;

namespace
{
struct PtrInfo
{
	spv::Id id = 0;
	spv::StorageClass sc = spv::StorageClassPrivate;
	Type *pointee = nullptr; // LLVM type the pointer points at
};

static const char *md_str(MDNode *n, unsigned i)
{
	if (!n || i >= n->getNumOperands())
		return nullptr;
	auto *s = dyn_cast<MDString>(&n->getOperand(i));
	return s ? s->getString().c_str() : nullptr;
}
static bool md_int(MDNode *n, unsigned i, uint64_t &v)
{
	if (!n || i >= n->getNumOperands())
		return false;
	auto *c = dyn_cast<ConstantAsMetadata>(&n->getOperand(i));
	if (!c || !c->getValue())
		return false;
	v = c->getValue()->getUniqueInteger().getZExtValue();
	return true;
}
static int md_find(MDNode *n, const char *key)
{
	for (unsigned i = 0; n && i < n->getNumOperands(); i++)
	{
		auto *s = md_str(n, i);
		if (s && !strcmp(s, key))
			return int(i);
	}
	return -1;
}
static bool is_bool(Type *t)
{
	Type *s = t->getScalarType();
	return s->getTypeID() == Type::TypeID::IntegerTyID && s->getIntegerBitWidth() == 1;
}
static unsigned vec_n(Type *t)
{
	return t->getTypeID() == Type::TypeID::VectorTyID ? t->getVectorNumElements() : 1;
}

#define TR(x) do { if (getenv("AIR_TRACE")) fprintf(stderr, "trace: %s\n", x); } while (0)
struct Conv
{
	dxil_spv::SPIRVModule mod;
	spv::Builder &b;
	dxil_spv::CFGNodePool pool;
	Module *m = nullptr;
	Function *fn = nullptr;
	bool vertex = false;
	std::string err;
	Result *res = nullptr;

	spv::Id glsl = 0, t_uint = 0, t_int = 0, t_float = 0, t_bool = 0;
	UnorderedMap<const Value *, spv::Id> ids;
	UnorderedMap<const Value *, PtrInfo> ptrs;
	UnorderedMap<const Value *, spv::Id> handles;   // texture / sampler argument -> variable
	UnorderedMap<const Value *, spv::Id> img_types; // texture argument -> image type
	UnorderedMap<const Type *, spv::Id> tcache, tcache_explicit;
	UnorderedMap<BasicBlock *, CFGNode *> nodes;
	std::vector<spv::Id> out_vars;
	std::vector<Type *> out_types;
	CFGNode *cur = nullptr;
	Instruction *cur_inst = nullptr;
	int cur_bb = -1, cur_ix = 0;

	Conv() : b(mod.get_builder()) {}

	bool fail(const std::string &e)
	{
		if (err.empty())
			err = e + (cur_inst ? " (at block " + std::to_string(cur_bb) + " instruction " + std::to_string(cur_ix) + ")" : "");
		return false;
	}

	// ---- Metal layout (AIR datalayout: 3-element vectors take 4 slots) ----
	static void layout(Type *t, uint32_t &size, uint32_t &align)
	{
		switch (t->getTypeID())
		{
		case Type::TypeID::HalfTyID: size = align = 2; return;
		case Type::TypeID::FloatTyID: size = align = 4; return;
		case Type::TypeID::IntegerTyID:
		{
			unsigned w = t->getIntegerBitWidth();
			size = align = w <= 8 ? 1 : w <= 16 ? 2 : w <= 32 ? 4 : 8;
			return;
		}
		case Type::TypeID::VectorTyID:
		{
			uint32_t es, ea;
			layout(t->getVectorElementType(), es, ea);
			unsigned n = t->getVectorNumElements();
			size = align = es * (n == 3 ? 4 : n);
			return;
		}
		case Type::TypeID::ArrayTyID:
		{
			uint32_t es, ea;
			layout(t->getArrayElementType(), es, ea);
			es = (es + ea - 1) / ea * ea;
			size = es * uint32_t(t->getArrayNumElements());
			align = ea;
			return;
		}
		case Type::TypeID::StructTyID:
		{
			uint32_t off = 0, al = 1;
			for (unsigned i = 0; i < t->getStructNumElements(); i++)
			{
				uint32_t ms, ma;
				layout(t->getStructElementType(i), ms, ma);
				off = (off + ma - 1) / ma * ma + ms;
				al = ma > al ? ma : al;
			}
			size = (off + al - 1) / al * al;
			align = al;
			return;
		}
		default: size = align = 4; return;
		}
	}

	spv::Id type(Type *t, bool expl = false)
	{
		bool composite = t->getTypeID() == Type::TypeID::ArrayTyID || t->getTypeID() == Type::TypeID::StructTyID;
		if (!composite)
			expl = false;
		auto &cache = expl ? tcache_explicit : tcache;
		auto it = cache.find(t);
		if (it != cache.end())
			return it->second;
		spv::Id r = 0;
		switch (t->getTypeID())
		{
		case Type::TypeID::VoidTyID: r = b.makeVoidType(); break;
		case Type::TypeID::HalfTyID:
		case Type::TypeID::FloatTyID: r = t_float; break;
		case Type::TypeID::IntegerTyID: r = t->getIntegerBitWidth() == 1 ? t_bool : t_uint; break; // i8..i64 -> uint32
		case Type::TypeID::VectorTyID: r = b.makeVectorType(type(t->getVectorElementType()), int(t->getVectorNumElements())); break;
		case Type::TypeID::ArrayTyID:
		{
			uint32_t es = 0, ea = 1;
			if (expl)
			{
				layout(t->getArrayElementType(), es, ea);
				es = (es + ea - 1) / ea * ea;
			}
			r = b.makeArrayType(type(t->getArrayElementType(), expl), b.makeUintConstant(uint32_t(t->getArrayNumElements())), int(es));
			if (es)
				b.addDecoration(r, spv::DecorationArrayStride, int(es));
			break;
		}
		case Type::TypeID::StructTyID:
		{
			dxil_spv::Vector<spv::Id> mem;
			unsigned nmem = t->getStructNumElements();
			auto is_bytes = [](Type *x) {
				return x->getTypeID() == Type::TypeID::ArrayTyID && x->getArrayElementType()->getTypeID() == Type::TypeID::IntegerTyID &&
				       x->getArrayElementType()->getIntegerBitWidth() == 8;
			};
			// Trailing [N x i8] is Metal padding: leave it out of the SPIR-V struct.
			if (expl && nmem > 1 && is_bytes(t->getStructElementType(nmem - 1)))
				nmem--;
			for (unsigned i = 0; i < nmem; i++)
			{
				Type *mt = t->getStructElementType(i);
				if (expl && is_bytes(mt))
				{
					uint64_t words = (mt->getArrayNumElements() + 3) / 4;
					spv::Id at = b.makeArrayType(t_uint, b.makeUintConstant(uint32_t(words)), 4);
					b.addDecoration(at, spv::DecorationArrayStride, 4);
					mem.push_back(at);
				}
				else
					mem.push_back(type(mt, expl));
			}
			auto *st = cast<StructType>(t);
			std::string nm = st->hasName() ? st->getName().c_str() : "";
			if (nm.compare(0, 7, "struct.") == 0)
				nm = nm.substr(7);
			r = b.makeStructType(mem, nm.c_str());
			if (expl)
			{
				uint32_t off = 0;
				for (unsigned i = 0; i < nmem; i++)
				{
					uint32_t ms, ma;
					layout(t->getStructElementType(i), ms, ma);
					off = (off + ma - 1) / ma * ma;
					b.addMemberDecoration(r, i, spv::DecorationOffset, int(off));
					off += ms;
				}
			}
			break;
		}
		case Type::TypeID::PointerTyID:
			fail("pointer used as a value type");
			r = t_uint;
			break;
		default:
			fail("unsupported type");
			r = t_uint;
			break;
		}
		cache[t] = r;
		return r;
	}

	// ---- operations ----
	Operation *emit(spv::Op op, spv::Id type_id, std::initializer_list<spv::Id> args, spv::Id id = ~0u)
	{
		if (id == ~0u)
			id = type_id ? mod.allocate_id() : 0;
		auto *o = mod.allocate_op(op, id, type_id);
		for (auto a : args)
			o->add_id(a);
		cur->ir.operations.push_back(o);
		return o;
	}
	spv::Id ext(int inst, spv::Id type_id, std::initializer_list<spv::Id> args, spv::Id id)
	{
		auto *o = mod.allocate_op(spv::OpExtInst, id, type_id);
		o->add_id(glsl);
		o->add_literal(uint32_t(inst));
		for (auto a : args)
			o->add_id(a);
		cur->ir.operations.push_back(o);
		return id;
	}

	spv::Id constant(Value *v)
	{
		Type *t = v->getType();
		if (auto *ci = dyn_cast<ConstantInt>(v))
		{
			if (t->getIntegerBitWidth() == 1)
				return b.makeBoolConstant(ci->getUniqueInteger().getZExtValue() != 0);
			return b.makeUintConstant(uint32_t(ci->getUniqueInteger().getZExtValue()));
		}
		if (auto *cf = dyn_cast<ConstantFP>(v))
			return b.makeFloatConstant(t->getTypeID() == Type::TypeID::DoubleTyID ? float(cf->getValueAPF().convertToDouble())
			                                                                     : cf->getValueAPF().convertToFloat());
		if (isa<ConstantAggregateZero>(v) || isa<UndefValue>(v) || isa<ConstantPointerNull>(v))
			return b.makeNullConstant(type(t));
		if (auto *cv = dyn_cast<ConstantDataVector>(v))
		{
			dxil_spv::Vector<spv::Id> c;
			for (unsigned i = 0; i < cv->getNumElements(); i++)
				c.push_back(constant(cv->getElementAsConstant(i)));
			return b.makeCompositeConstant(type(t), c);
		}
		if (auto *ca = dyn_cast<ConstantAggregate>(v))
		{
			dxil_spv::Vector<spv::Id> c;
			for (unsigned i = 0; i < ca->getNumOperands(); i++)
				c.push_back(constant(ca->getOperand(i)));
			return b.makeCompositeConstant(type(t), c);
		}
		fail("unsupported constant kind " + std::to_string(int(v->get_value_kind())));
		return b.makeNullConstant(type(t));
	}

	spv::Id val(Value *v)
	{
		auto it = ids.find(v);
		if (it != ids.end())
			return it->second;
		if (isa<Instruction>(v))
		{
			spv::Id id = mod.allocate_id(); // forward reference (PHI back-edges)
			ids[v] = id;
			return id;
		}
		if (isa<Constant>(v) || isa<UndefValue>(v))
		{
			spv::Id id = constant(v);
			ids[v] = id;
			return id;
		}
		fail("value without a mapping");
		return b.makeUintConstant(0);
	}

	static uint64_t cint(Value *v, bool &ok)
	{
		auto *c = dyn_cast<ConstantInt>(v);
		ok = c != nullptr;
		return c ? c->getUniqueInteger().getZExtValue() : 0;
	}

	// Walk the "first member" chain so the pointee matches the accessed type
	// (opaque pointers let LLVM load a struct's first field through the struct pointer).
	static bool punnable(Type *a, Type *b2)
	{
		// same-size 32-bit scalar / vector types (float <-> int reinterpretation)
		auto ok = [](Type *x) {
			Type *sc = x->getScalarType();
			return x->getTypeID() != Type::TypeID::StructTyID && x->getTypeID() != Type::TypeID::ArrayTyID &&
			       (sc->getTypeID() == Type::TypeID::FloatTyID ||
			        (sc->getTypeID() == Type::TypeID::IntegerTyID && sc->getIntegerBitWidth() == 32));
		};
		return ok(a) && ok(b2) && vec_n(a) == vec_n(b2);
	}

	// On success with *punned set, the pointee is a same-size type that needs an OpBitcast.
	bool adjust_ptr(PtrInfo &p, Type *want, bool *punned = nullptr)
	{
		spv::Id want_t = type(want);
		Type *t = p.pointee;
		std::vector<spv::Id> chain;
		if (punned)
			*punned = false;
		auto done = [&](Type *x) { return type(x) == want_t || (punned && punnable(x, want)); };
		for (int depth = 0; depth < 8 && t && !done(t); depth++)
		{
			if (t->getTypeID() == Type::TypeID::StructTyID)
				t = t->getStructElementType(0);
			else if (t->getTypeID() == Type::TypeID::ArrayTyID)
				t = t->getArrayElementType();
			else
				return fail("cannot reinterpret pointer");
			chain.push_back(b.makeUintConstant(0));
		}
		if (!t || !done(t))
			return fail("pointer type mismatch");
		if (punned)
			*punned = type(t) != want_t;
		if (chain.empty())
			return true;
		bool expl = p.sc == spv::StorageClassStorageBuffer;
		auto *o = emit(spv::OpAccessChain, b.makePointer(p.sc, type(t, expl)), { p.id });
		for (auto c : chain)
			o->add_id(c);
		p.id = o->id;
		p.pointee = t;
		return true;
	}

	bool get_ptr(Value *v, PtrInfo &p)
	{
		auto it = ptrs.find(v);
		if (it == ptrs.end())
			return fail("unknown pointer");
		p = it->second;
		return true;
	}

	spv::Id handle(Value *v)
	{
		auto it = handles.find(v);
		if (it == handles.end())
		{
			fail("texture/sampler argument without binding");
			return 0;
		}
		return it->second;
	}

	// ---- entry interface from AIR metadata ----
	bool setup_interface(CFGNode *entry)
	{
		auto *nm = m->getNamedMetadata(vertex ? "air.vertex" : "air.fragment");
		if (!nm || nm->getNumOperands() < 1)
			return fail("no air.vertex / air.fragment metadata");
		TR("nm");
		MDNode *ep = nm->getOperand(0);
		TR("ep");
		if (ep->getNumOperands() < 3)
			return fail("malformed entry metadata");
		auto *outs = dyn_cast<MDNode>(&ep->getOperand(1));
		auto *ins = dyn_cast<MDNode>(&ep->getOperand(2));
		if (!outs || !ins)
			return fail("malformed entry metadata");
		int set = vertex ? 0 : 1;          // stage (reported); all resources live in descriptor set 0 (one push set)
		int boff = vertex ? 0 : 64;        // fragment bindings follow the vertex ones
		TR("md ok");

		// Outputs, in return-value order.
		Type *rt = fn->getFunctionType()->getReturnType();
		bool rstruct = rt->getTypeID() == Type::TypeID::StructTyID;
		unsigned nout = outs->getNumOperands();
		for (unsigned i = 0; i < nout; i++)
		{
			auto *o = dyn_cast<MDNode>(&outs->getOperand(i));
			Type *t = rstruct ? rt->getStructElementType(i) : rt;
			const char *kind = md_str(o, 0);
			if (!kind)
				return fail("malformed output metadata");
			spv::Id var = mod.create_variable(spv::StorageClassOutput, type(t), nullptr);
			if (!strcmp(kind, "air.position"))
			{
				b.addDecoration(var, spv::DecorationBuiltIn, spv::BuiltInPosition);
				mod.register_builtin_shader_output(var, spv::BuiltInPosition);
			}
			else if (!strcmp(kind, "air.depth"))
			{
				b.addDecoration(var, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
				mod.register_builtin_shader_output(var, spv::BuiltInFragDepth);
				b.addExecutionMode(mod.get_entry_function(), spv::ExecutionModeDepthReplacing);
			}
			else if (!strcmp(kind, "air.render_target"))
			{
				uint64_t loc = 0;
				md_int(o, 1, loc);
				b.addDecoration(var, spv::DecorationLocation, int(loc));
			}
			else if (!strcmp(kind, "air.vertex_output"))
			{
				const char *u = md_str(o, 1);
				int loc = 0;
				if (!u || sscanf(u, "user(locn%d)", &loc) != 1)
					return fail("unknown vertex output name");
				b.addDecoration(var, spv::DecorationLocation, loc);
			}
			else
				return fail(std::string("unsupported output ") + kind);
			out_vars.push_back(var);
			TR("output");
			out_types.push_back(t);
		}

		// Inputs and resources (one per function argument).
		cur = entry;
		for (unsigned i = 0; i < ins->getNumOperands(); i++)
		{
			auto *n = dyn_cast<MDNode>(&ins->getOperand(i));
			uint64_t argno = 0;
			if (!n || !md_int(n, 0, argno))
				return fail("malformed input metadata");
			const Argument *carg = fn->getArg(unsigned(argno));
			Value *arg = const_cast<Argument *>(carg);
			const char *kind = md_str(n, 1);
			if (!kind)
				return fail("malformed input metadata");
			int li = md_find(n, "air.location_index");
			uint64_t index = 0;
			if (li >= 0)
				md_int(n, unsigned(li + 1), index);
			Type *t = arg->getType();
			TR(kind);
			{
				auto mstr = [&](const char *k) -> std::string { int x = md_find(n, k); const char *v = x >= 0 ? md_str(n, unsigned(x + 1)) : nullptr; return v ? v : ""; };
				auto mint = [&](const char *k) -> uint32_t { int x = md_find(n, k); uint64_t v = 0; if (x >= 0) md_int(n, unsigned(x + 1), v); return uint32_t(v); };
				int ak = !strcmp(kind, "air.buffer") ? 0 : !strcmp(kind, "air.texture") ? 1 : !strcmp(kind, "air.sampler") ? 2 : -1;
				if (ak >= 0)
				{
					int acc = md_find(n, "air.read_write") >= 0 ? 1 : md_find(n, "air.write") >= 0 ? 2 : 0;
					res->args.push_back({ ak, int(index), mstr("air.arg_name"), mstr("air.arg_type_name"), mint("air.arg_type_size"),
					                      mint("air.arg_type_align_size"), acc, {} });
					int sti = md_find(n, "air.struct_type_info");
					auto *info = sti >= 0 ? dyn_cast<MDNode>(&n->getOperand(unsigned(sti + 1))) : nullptr;
					for (unsigned k = 0; info && k + 4 < info->getNumOperands(); k += 5)
					{
						uint64_t o = 0, sz = 0, c = 0;
						md_int(info, k, o); md_int(info, k + 1, sz); md_int(info, k + 2, c);
						const char *tn = md_str(info, k + 3), *nm = md_str(info, k + 4);
						res->args.back().members.push_back({ uint32_t(o), uint32_t(sz), uint32_t(c), tn ? tn : "", nm ? nm : "" });
					}
				}
				else if (!strcmp(kind, "air.vertex_input"))
					res->attrs.push_back({ int(index), mstr("air.arg_name"), mstr("air.arg_type_name") });
			}

			if (!strcmp(kind, "air.vertex_input") || !strcmp(kind, "air.fragment_input") || !strcmp(kind, "air.position"))
			{
				spv::Id var = mod.create_variable(spv::StorageClassInput, type(t), nullptr);
				if (!strcmp(kind, "air.position"))
				{
					b.addDecoration(var, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
					mod.register_builtin_shader_input(var, spv::BuiltInFragCoord);
				}
				else if (!strcmp(kind, "air.vertex_input"))
					b.addDecoration(var, spv::DecorationLocation, int(index));
				else
				{
					const char *u = md_str(n, 2);
					int loc = 0;
					if (!u || sscanf(u, "user(locn%d)", &loc) != 1)
						return fail("unknown fragment input name");
					b.addDecoration(var, spv::DecorationLocation, loc);
					if (md_find(n, "air.no_perspective") >= 0)
						b.addDecoration(var, spv::DecorationNoPerspective);
					if (md_find(n, "air.flat") >= 0 || t->getScalarType()->getTypeID() == Type::TypeID::IntegerTyID)
						b.addDecoration(var, spv::DecorationFlat);
					if (md_find(n, "air.centroid") >= 0)
						b.addDecoration(var, spv::DecorationCentroid);
				}
				ids[arg] = emit(spv::OpLoad, type(t), { var })->id;
			}
			else if (!strcmp(kind, "air.buffer"))
			{
				// The struct type comes from GEP users; a buffer only loaded directly gets a wrapper struct.
				Type *st = nullptr, *direct = nullptr;
				for (auto &bb : *fn)
					for (auto &in : bb)
					{
						if (auto *g = dyn_cast<GetElementPtrInst>(&in))
						{
							if (g->getOperand(0) == arg && g->getSourceElementType())
								st = g->getSourceElementType();
						}
						else if (auto *l = dyn_cast<LoadInst>(&in))
						{
							if (l->getPointerOperand() == arg)
								direct = l->getType();
						}
					}
				if (!st && !direct)
					continue; // unused
				if (!st || st->getTypeID() != Type::TypeID::StructTyID)
				{
					Vector<Type *> mem;
					mem.push_back(st ? st : direct);
					st = StructType::get(m->getContext(), mem, "");
				}
				// Cross-check the layout against Apple's own struct_type_info (offset, size, ?, type, name per member).
				int sti = md_find(n, "air.struct_type_info");
				if (sti >= 0 && getenv("AIR_CHECK_LAYOUT"))
				{
					auto *info = dyn_cast<MDNode>(&n->getOperand(unsigned(sti + 1)));
					std::vector<uint32_t> mine;
					uint32_t off = 0;
					for (unsigned k = 0; k < st->getStructNumElements(); k++)
					{
						uint32_t ms, ma;
						Type *mt = st->getStructElementType(k);
						layout(mt, ms, ma);
						off = (off + ma - 1) / ma * ma;
						bool pad = mt->getTypeID() == Type::TypeID::ArrayTyID && mt->getArrayElementType()->getTypeID() == Type::TypeID::IntegerTyID &&
						           mt->getArrayElementType()->getIntegerBitWidth() == 8;
						if (!pad)
							mine.push_back(off);
						off += ms;
					}
					unsigned nm = info ? info->getNumOperands() / 5 : 0;
					bool match = nm == mine.size();
					for (unsigned k = 0; match && k < nm; k++)
					{
						uint64_t o = 0;
						md_int(info, k * 5, o);
						match = o == mine[k];
					}
					fprintf(stderr, "layout %s: %u members, %s\n", md_str(n, unsigned(md_find(n, "air.arg_type_name") + 1)), nm, match ? "match" : "MISMATCH");
				}
				spv::Id bt = type(st, true);
				b.addDecoration(bt, spv::DecorationBlock);
				spv::Id var = mod.create_variable(spv::StorageClassStorageBuffer, bt, nullptr);
				b.addDecoration(var, spv::DecorationDescriptorSet, 0);
				b.addDecoration(var, spv::DecorationBinding, boff + int(index));
				b.addDecoration(var, spv::DecorationNonWritable);
				ptrs[arg] = { var, spv::StorageClassStorageBuffer, st };
				res->bindings.push_back({ 0, int(index), set, boff + int(index) });
			}
			else if (!strcmp(kind, "air.texture"))
			{
				int tni = md_find(n, "air.arg_type_name");
				const char *tn = tni >= 0 ? md_str(n, unsigned(tni + 1)) : nullptr;
				spv::Dim dim = spv::Dim2D;
				if (tn && !strncmp(tn, "texture1d<float", 15))
				{
					dim = spv::Dim1D;
					b.addCapability(spv::CapabilitySampled1D);
				}
				else if (tn && !strncmp(tn, "texture3d<float", 15))
					dim = spv::Dim3D;
				else if (tn && !strncmp(tn, "texturecube<float", 17))
					dim = spv::DimCube;
				else if (!tn || strncmp(tn, "texture2d<float", 15))
					return fail(std::string("unsupported texture type ") + (tn ? tn : "?"));
				spv::Id it = b.makeImageType(t_float, dim, false, false, false, 1, spv::ImageFormatUnknown);
				spv::Id var = mod.create_variable(spv::StorageClassUniformConstant, it, nullptr);
				b.addDecoration(var, spv::DecorationDescriptorSet, 0);
				b.addDecoration(var, spv::DecorationBinding, boff + int(32 + index));
				handles[arg] = var;
				img_types[arg] = it;
				res->bindings.push_back({ 1, int(index), set, boff + int(32 + index) });
			}
			else if (!strcmp(kind, "air.sampler"))
			{
				spv::Id var = mod.create_variable(spv::StorageClassUniformConstant, b.makeSamplerType(), nullptr);
				b.addDecoration(var, spv::DecorationDescriptorSet, 0);
				b.addDecoration(var, spv::DecorationBinding, boff + int(48 + index));
				handles[arg] = var;
				res->bindings.push_back({ 2, int(index), set, boff + int(48 + index) });
			}
			else
				return fail(std::string("unsupported input ") + kind);
		}
		return true;
	}

	spv::Id splat(spv::Id scalar_const, spv::Id vec_type, unsigned n)
	{
		if (n <= 1)
			return scalar_const;
		return b.makeCompositeConstant(vec_type, dxil_spv::Vector<spv::Id>(n, scalar_const));
	}

	// ---- intrinsic calls ----
	bool call(CallInst *ci, bool &killed)
	{
		auto *f = ci->getCalledFunction();
		if (!f)
			return fail("indirect call");
		std::string name = f->getName().c_str();
		auto starts = [&](const char *p) { return name.compare(0, strlen(p), p) == 0; };
		if (starts("llvm.lifetime."))
			return true;
		if (name == "air.discard_fragment")
		{
			killed = true;
			return true;
		}
		Type *t = ci->getType();
		spv::Id rt = type(t);
		spv::Id id = val(ci);
		auto A = [&](unsigned i) { return val(ci->getArgOperand(i)); };
		unsigned n = vec_n(t);

		if (starts("air.convert."))
		{
			// air.convert.<dst kind>.<dst type>.<src kind>.<src type>
			char dk = name[12];
			Type *st = ci->getArgOperand(0)->getType();
			size_t p2 = name.find('.', 14);
			char sk = p2 != std::string::npos ? name[p2 + 1] : '?';
			if (is_bool(st))
			{
				spv::Id one = dk == 'f' ? b.makeFloatConstant(1.0f) : b.makeUintConstant(1);
				spv::Id zero = dk == 'f' ? b.makeFloatConstant(0.0f) : b.makeUintConstant(0);
				emit(spv::OpSelect, rt, { A(0), splat(one, rt, n), splat(zero, rt, n) }, id);
			}
			else if (dk == 'f' && st->getScalarType()->isFloatingPointTy())
				emit(spv::OpCopyObject, rt, { A(0) }, id);
			else if (dk == 'f')
				emit(sk == 's' ? spv::OpConvertSToF : spv::OpConvertUToF, rt, { A(0) }, id);
			else if (st->getScalarType()->isFloatingPointTy())
				emit(dk == 's' ? spv::OpConvertFToS : spv::OpConvertFToU, rt, { A(0) }, id);
			else
				emit(spv::OpCopyObject, rt, { A(0) }, id);
			return true;
		}

		struct G { const char *n; int inst; unsigned args; };
		static const G g[] = {
			{ "air.fast_clamp.", GLSLstd450FClamp, 3 }, { "air.clamp.", GLSLstd450FClamp, 3 },
			{ "air.mix.", GLSLstd450FMix, 3 }, { "air.fast_fabs.", GLSLstd450FAbs, 1 },
			{ "air.fabs.", GLSLstd450FAbs, 1 }, { "air.fast_fract.", GLSLstd450Fract, 1 },
			{ "air.fast_fmin.", GLSLstd450FMin, 2 }, { "air.fast_fmax.", GLSLstd450FMax, 2 },
			{ "air.fast_sin.", GLSLstd450Sin, 1 }, { "air.fast_cos.", GLSLstd450Cos, 1 },
			{ "air.fast_sqrt.", GLSLstd450Sqrt, 1 }, { "air.fast_rsqrt.", GLSLstd450InverseSqrt, 1 },
			{ "air.fast_powr.", GLSLstd450Pow, 2 }, { "air.fast_pow.", GLSLstd450Pow, 2 },
			{ "air.atan2.", GLSLstd450Atan2, 2 }, { "air.fast_atan2.", GLSLstd450Atan2, 2 },
			{ "air.fast_floor.", GLSLstd450Floor, 1 }, { "air.fast_exp2.", GLSLstd450Exp2, 1 },
			{ "air.fast_log2.", GLSLstd450Log2, 1 },
		};
		for (auto &e : g)
			if (starts(e.n))
			{
				if (e.args == 1)
					ext(e.inst, rt, { A(0) }, id);
				else if (e.args == 2)
					ext(e.inst, rt, { A(0), A(1) }, id);
				else
					ext(e.inst, rt, { A(0), A(1), A(2) }, id);
				return true;
			}
		if (starts("air.dot."))
		{
			emit(spv::OpDot, rt, { A(0), A(1) }, id);
			return true;
		}
		if (starts("air.extract_bits.u."))
		{
			emit(spv::OpBitFieldUExtract, rt, { A(0), A(1), A(2) }, id);
			return true;
		}
		if (starts("air.sample_texture_") || starts("air.read_texture_"))
		{
			bool read = starts("air.read_texture_");
			Value *tex = ci->getArgOperand(0);
			spv::Id tex_var = handle(tex);
			auto iti = img_types.find(tex);
			if (!tex_var || iti == img_types.end())
				return fail("texture handle");
			spv::Id it = iti->second;
			spv::Id v4 = type(t->getStructElementType(0)); // result is { <4 x float>, i8 }
			spv::Id img = emit(spv::OpLoad, it, { tex_var })->id;
			spv::Id sampled;
			if (read)
			{
				auto *o = emit(spv::OpImageFetch, v4, { img, A(1) });
				o->add_literal(spv::ImageOperandsLodMask);
				o->add_id(A(2));
				sampled = o->id;
			}
			else
			{
				spv::Id smp = emit(spv::OpLoad, b.makeSamplerType(), { handle(ci->getArgOperand(1)) })->id;
				spv::Id si = emit(spv::OpSampledImage, b.makeSampledImageType(it), { img, smp })->id;
				bool ok = false;
				bool has_off = ci->getNumArgOperands() > 5 && cint(ci->getArgOperand(5), ok) != 0;
				uint64_t lod_mode = ci->getNumArgOperands() > 8 ? cint(ci->getArgOperand(8), ok) : 0;
				if (lod_mode != 0)
					return fail("sample with explicit lod/bias/grad not implemented");
				uint32_t mask = 0;
				Operation *o;
				if (vertex)
				{
					o = emit(spv::OpImageSampleExplicitLod, v4, { si, A(2) });
					mask |= spv::ImageOperandsLodMask;
				}
				else
					o = emit(spv::OpImageSampleImplicitLod, v4, { si, A(2) });
				spv::Id off = 0;
				if (has_off)
				{
					Value *ov = ci->getArgOperand(4);
					unsigned on = vec_n(ov->getType());
					dxil_spv::Vector<spv::Id> c;
					for (unsigned k = 0; k < on; k++)
					{
						Value *e = ov;
						if (on > 1)
							e = isa<ConstantDataVector>(ov) ? cast<ConstantDataVector>(ov)->getElementAsConstant(k) : nullptr;
						bool ok2 = false;
						int x = e ? int(int32_t(cint(e, ok2))) : 0;
						if (!isa<ConstantAggregateZero>(ov) && !ok2)
							return fail("non-constant texel offset");
						c.push_back(b.makeIntConstant(x));
					}
					off = on > 1 ? b.makeCompositeConstant(b.makeVectorType(t_int, int(on)), c) : c[0];
					mask |= spv::ImageOperandsConstOffsetMask;
				}
				if (mask)
				{
					o->add_literal(mask);
					if (mask & spv::ImageOperandsLodMask)
						o->add_id(b.makeFloatConstant(0.0f));
					if (off)
						o->add_id(off);
				}
				sampled = o->id;
			}
			emit(spv::OpCompositeConstruct, rt, { sampled, b.makeUintConstant(0) }, id);
			return true;
		}
		return fail("unsupported call " + name);
	}

	bool inst(Instruction *in, bool &killed)
	{
		Type *t = in->getType();
		if (auto *bo = dyn_cast<BinaryOperator>(in))
		{
			bool bl = is_bool(t);
			spv::Op op;
			switch (bo->getOpcode())
			{
			case Instruction::FAdd: op = spv::OpFAdd; break;
			case Instruction::FSub: op = spv::OpFSub; break;
			case Instruction::FMul: op = spv::OpFMul; break;
			case Instruction::FDiv: op = spv::OpFDiv; break;
			case Instruction::FRem: op = spv::OpFRem; break;
			case Instruction::Add: op = spv::OpIAdd; break;
			case Instruction::Sub: op = spv::OpISub; break;
			case Instruction::Mul: op = spv::OpIMul; break;
			case Instruction::UDiv: op = spv::OpUDiv; break;
			case Instruction::SDiv: op = spv::OpSDiv; break;
			case Instruction::URem: op = spv::OpUMod; break;
			case Instruction::SRem: op = spv::OpSRem; break;
			case Instruction::Shl: op = spv::OpShiftLeftLogical; break;
			case Instruction::LShr: op = spv::OpShiftRightLogical; break;
			case Instruction::AShr: op = spv::OpShiftRightArithmetic; break;
			case Instruction::And: op = bl ? spv::OpLogicalAnd : spv::OpBitwiseAnd; break;
			case Instruction::Or: op = bl ? spv::OpLogicalOr : spv::OpBitwiseOr; break;
			case Instruction::Xor: op = bl ? spv::OpLogicalNotEqual : spv::OpBitwiseXor; break;
			default: return fail("binary op");
			}
			emit(op, type(t), { val(in->getOperand(0)), val(in->getOperand(1)) }, val(in));
			return true;
		}
		if (auto *uo = dyn_cast<UnaryOperator>(in))
		{
			emit(uo->getOpcode() == UnaryOperator::UnaryOps::FNeg ? spv::OpFNegate : spv::OpSNegate, type(t),
			     { val(in->getOperand(0)) }, val(in));
			return true;
		}
		if (auto *c = dyn_cast<CastInst>(in))
		{
			Value *s = in->getOperand(0);
			Type *st = s->getType();
			if (t->getTypeID() == Type::TypeID::PointerTyID)
			{
				// ptr -> ptr bitcast / addrspacecast: same storage, keep the known pointee
				PtrInfo p;
				if (!get_ptr(s, p))
					return false;
				ptrs[in] = p;
				return true;
			}
			spv::Id rt = type(t), sv = val(s), id = val(in);
			unsigned n = vec_n(t);
			switch (c->getOpcode())
			{
			case Instruction::ZExt:
			case Instruction::SExt:
				if (is_bool(st))
					emit(spv::OpSelect, rt,
					     { sv, splat(b.makeUintConstant(c->getOpcode() == Instruction::ZExt ? 1u : ~0u), rt, n), splat(b.makeUintConstant(0), rt, n) }, id);
				else
					emit(spv::OpCopyObject, rt, { sv }, id); // all integers are 32-bit here
				return true;
			case Instruction::Trunc:
				if (is_bool(t))
				{
					spv::Id st_ = type(st);
					spv::Id a = emit(spv::OpBitwiseAnd, st_, { sv, splat(b.makeUintConstant(1), st_, n) })->id;
					emit(spv::OpINotEqual, rt, { a, splat(b.makeUintConstant(0), st_, n) }, id);
				}
				else
					emit(spv::OpCopyObject, rt, { sv }, id);
				return true;
			case Instruction::FPToUI: emit(spv::OpConvertFToU, rt, { sv }, id); return true;
			case Instruction::FPToSI: emit(spv::OpConvertFToS, rt, { sv }, id); return true;
			case Instruction::UIToFP:
				if (is_bool(st))
					emit(spv::OpSelect, rt, { sv, splat(b.makeFloatConstant(1.0f), rt, n), splat(b.makeFloatConstant(0.0f), rt, n) }, id);
				else
					emit(spv::OpConvertUToF, rt, { sv }, id);
				return true;
			case Instruction::SIToFP:
				if (is_bool(st))
					emit(spv::OpSelect, rt, { sv, splat(b.makeFloatConstant(-1.0f), rt, n), splat(b.makeFloatConstant(0.0f), rt, n) }, id);
				else
					emit(spv::OpConvertSToF, rt, { sv }, id);
				return true;
			case Instruction::FPTrunc:
			case Instruction::FPExt:
				emit(spv::OpCopyObject, rt, { sv }, id);
				return true;
			case Instruction::BitCast:
			{
				// Halves are widened to float, so packed-half reinterpretations become pack/unpack.
				bool dh = t->getScalarType()->getTypeID() == Type::TypeID::HalfTyID;
				bool sh = st->getScalarType()->getTypeID() == Type::TypeID::HalfTyID;
				if (dh || sh)
				{
					if (dh && vec_n(t) == 2 && !sh && vec_n(st) == 1 && st->getScalarType()->getIntegerBitWidth() == 32)
						ext(GLSLstd450UnpackHalf2x16, rt, { sv }, id);
					else if (sh && vec_n(st) == 2 && !dh && vec_n(t) == 1 && t->getScalarType()->getIntegerBitWidth() == 32)
						ext(GLSLstd450PackHalf2x16, rt, { sv }, id);
					else if (dh && sh)
						emit(spv::OpCopyObject, rt, { sv }, id);
					else
						return fail("unsupported half bitcast");
					return true;
				}
				emit(rt == type(st) ? spv::OpCopyObject : spv::OpBitcast, rt, { sv }, id);
				return true;
			}
			default:
				return fail("cast op " + std::to_string(int(c->getOpcode())));
			}
		}
		if (auto *cmp = dyn_cast<CmpInst>(in))
		{
			spv::Op op;
			switch (cmp->getPredicate())
			{
			case Instruction::FCMP_OEQ: op = spv::OpFOrdEqual; break;
			case Instruction::FCMP_OGT: op = spv::OpFOrdGreaterThan; break;
			case Instruction::FCMP_OGE: op = spv::OpFOrdGreaterThanEqual; break;
			case Instruction::FCMP_OLT: op = spv::OpFOrdLessThan; break;
			case Instruction::FCMP_OLE: op = spv::OpFOrdLessThanEqual; break;
			case Instruction::FCMP_ONE: op = spv::OpFOrdNotEqual; break;
			case Instruction::FCMP_UEQ: op = spv::OpFUnordEqual; break;
			case Instruction::FCMP_UGT: op = spv::OpFUnordGreaterThan; break;
			case Instruction::FCMP_UGE: op = spv::OpFUnordGreaterThanEqual; break;
			case Instruction::FCMP_ULT: op = spv::OpFUnordLessThan; break;
			case Instruction::FCMP_ULE: op = spv::OpFUnordLessThanEqual; break;
			case Instruction::FCMP_UNE: op = spv::OpFUnordNotEqual; break;
			case Instruction::ICMP_EQ: op = spv::OpIEqual; break;
			case Instruction::ICMP_NE: op = spv::OpINotEqual; break;
			case Instruction::ICMP_UGT: op = spv::OpUGreaterThan; break;
			case Instruction::ICMP_UGE: op = spv::OpUGreaterThanEqual; break;
			case Instruction::ICMP_ULT: op = spv::OpULessThan; break;
			case Instruction::ICMP_ULE: op = spv::OpULessThanEqual; break;
			case Instruction::ICMP_SGT: op = spv::OpSGreaterThan; break;
			case Instruction::ICMP_SGE: op = spv::OpSGreaterThanEqual; break;
			case Instruction::ICMP_SLT: op = spv::OpSLessThan; break;
			case Instruction::ICMP_SLE: op = spv::OpSLessThanEqual; break;
			default: return fail("compare predicate");
			}
			if (is_bool(in->getOperand(0)->getType()))
			{
				if (op == spv::OpIEqual) op = spv::OpLogicalEqual;
				else if (op == spv::OpINotEqual) op = spv::OpLogicalNotEqual;
				else return fail("ordered compare on bool");
			}
			emit(op, type(t), { val(in->getOperand(0)), val(in->getOperand(1)) }, val(in));
			return true;
		}
		if (isa<SelectInst>(in))
		{
			// bc operand order: condition, true value, false value
			Value *cv = in->getOperand(0), *tv = in->getOperand(1), *fv = in->getOperand(2);
			spv::Id c = val(cv);
			unsigned n = vec_n(t);
			if (n > 1 && vec_n(cv->getType()) == 1)
			{
				auto *o = emit(spv::OpCompositeConstruct, b.makeVectorType(t_bool, int(n)), {});
				for (unsigned i = 0; i < n; i++)
					o->add_id(c);
				c = o->id;
			}
			emit(spv::OpSelect, type(t), { c, val(tv), val(fv) }, val(in));
			return true;
		}
		if (auto *ee = dyn_cast<ExtractElementInst>(in))
		{
			bool ok;
			uint64_t k = cint(ee->getIndexOperand(), ok);
			if (ok)
				emit(spv::OpCompositeExtract, type(t), { val(ee->getVectorOperand()) }, val(in))->add_literal(uint32_t(k));
			else
				emit(spv::OpVectorExtractDynamic, type(t), { val(ee->getVectorOperand()), val(ee->getIndexOperand()) }, val(in));
			return true;
		}
		if (isa<InsertElementInst>(in))
		{
			bool ok;
			uint64_t k = cint(in->getOperand(2), ok);
			if (ok)
				emit(spv::OpCompositeInsert, type(t), { val(in->getOperand(1)), val(in->getOperand(0)) }, val(in))->add_literal(uint32_t(k));
			else
				emit(spv::OpVectorInsertDynamic, type(t), { val(in->getOperand(0)), val(in->getOperand(1)), val(in->getOperand(2)) }, val(in));
			return true;
		}
		if (auto *sv = dyn_cast<ShuffleVectorInst>(in))
		{
			auto *o = emit(spv::OpVectorShuffle, type(t), { val(in->getOperand(0)), val(in->getOperand(1)) }, val(in));
			for (unsigned i = 0; i < t->getVectorNumElements(); i++)
			{
				int mv = sv->getMaskValue(i);
				o->add_literal(mv < 0 ? 0xffffffffu : uint32_t(mv));
			}
			return true;
		}
		if (auto *ev = dyn_cast<ExtractValueInst>(in))
		{
			auto *o = emit(spv::OpCompositeExtract, type(t), { val(ev->getAggregateOperand()) }, val(in));
			for (unsigned i = 0; i < ev->getNumIndices(); i++)
				o->add_literal(ev->getIndices()[i]);
			return true;
		}
		if (auto *iv = dyn_cast<InsertValueInst>(in))
		{
			auto *o = emit(spv::OpCompositeInsert, type(t), { val(iv->getInsertedValueOperand()), val(iv->getAggregateOperand()) }, val(in));
			for (unsigned i = 0; i < iv->getNumIndices(); i++)
				o->add_literal(iv->getIndices()[i]);
			return true;
		}
		if (isa<AllocaInst>(in))
		{
			// Private (not Function) storage: avoids placing OpVariable in the entry block; same semantics here.
			Type *et = t->getPointerElementType();
			spv::Id var = mod.create_variable(spv::StorageClassPrivate, type(et), nullptr);
			ptrs[in] = { var, spv::StorageClassPrivate, et };
			return true;
		}
		if (auto *g = dyn_cast<GetElementPtrInst>(in))
		{
			PtrInfo base;
			if (!get_ptr(in->getOperand(0), base))
				return false;
			Type *src = g->getSourceElementType();
			if (src && type(src) != type(base.pointee) && !adjust_ptr(base, src))
				return false;
			bool ok;
			if (in->getNumOperands() < 2 || cint(in->getOperand(1), ok) != 0 || !ok)
				return fail("GEP with non-zero first index");
			if (in->getNumOperands() == 2)
			{
				ptrs[in] = base;
				return true;
			}
			Type *rt = t->getPointerElementType();
			bool expl = base.sc == spv::StorageClassStorageBuffer;
			auto *o = emit(spv::OpAccessChain, b.makePointer(base.sc, type(rt, expl)), { base.id });
			for (unsigned i = 2; i < in->getNumOperands(); i++)
			{
				Value *ix = in->getOperand(i);
				bool c;
				uint64_t k = cint(ix, c);
				o->add_id(c ? b.makeUintConstant(uint32_t(k)) : val(ix));
			}
			ptrs[in] = { o->id, base.sc, rt };
			return true;
		}
		if (auto *ld = dyn_cast<LoadInst>(in))
		{
			PtrInfo p;
			bool pun = false;
			if (!get_ptr(ld->getPointerOperand(), p) || !adjust_ptr(p, t, &pun))
				return false;
			if (pun)
			{
				spv::Id raw = emit(spv::OpLoad, type(p.pointee), { p.id })->id;
				emit(spv::OpBitcast, type(t), { raw }, val(in));
			}
			else
				emit(spv::OpLoad, type(t), { p.id }, val(in));
			return true;
		}
		if (isa<StoreInst>(in))
		{
			// bc operand order: value, pointer
			Value *v = in->getOperand(0), *pv = in->getOperand(1);
			PtrInfo p;
			bool pun = false;
			if (!get_ptr(pv, p) || !adjust_ptr(p, v->getType(), &pun))
				return false;
			spv::Id sv = val(v);
			if (pun)
				sv = emit(spv::OpBitcast, type(p.pointee), { sv })->id;
			emit(spv::OpStore, 0, { p.id, sv }, 0);
			return true;
		}
		if (auto *ci = dyn_cast<CallInst>(in))
			return call(ci, killed);
		return fail("unsupported instruction kind " + std::to_string(int(in->get_value_kind())));
	}

	bool run(const uint8_t *bc, size_t size)
	{
		LLVMContext ctx;
		m = parseIR(ctx, bc, size);
		if (!m)
			return fail("bitcode parse failed");
		for (auto *f : *m)
			if (!f->empty())
			{
				if (fn)
					return fail("more than one function body");
				fn = f;
			}
		if (!fn)
			return fail("no function body");
		vertex = m->getNamedMetadata("air.vertex") != nullptr;
		if (!vertex && !m->getNamedMetadata("air.fragment"))
			return fail("not a vertex or fragment shader");
		res->stage = vertex ? 0 : 1;
		res->entry = fn->getName().c_str();

		TR("parsed");
		mod.emit_entry_point(vertex ? spv::ExecutionModelVertex : spv::ExecutionModelFragment, "main", false, spv::MemoryModelGLSL450);
		glsl = b.import("GLSL.std.450");
		t_uint = b.makeUintType(32);
		t_int = b.makeIntType(32);
		t_float = b.makeFloatType(32);
		t_bool = b.makeBoolType();

		TR("types");
		unsigned idx = 0;
		for (auto &bb : *fn)
		{
			auto *n = pool.create_node();
			n->name = std::to_string(idx++).c_str();
			nodes[&bb] = n;
		}
		CFGNode *entry = nodes[&fn->getEntryBlock()];
		TR("nodes");
		if (!setup_interface(entry))
			return false;
		TR("interface");

		for (auto &bb : *fn)
		{
			cur = nodes[&bb];
			cur_bb++;
			cur_ix = 0;
			bool killed = false;
			for (auto &i : bb)
			{
				auto *in = &i;
				cur_inst = in;
				cur_ix++;
				if (auto *phi = dyn_cast<PHINode>(in))
				{
					dxil_spv::PHI p;
					p.id = val(phi);
					p.type_id = type(phi->getType());
					for (unsigned k = 0; k < phi->getNumIncomingValues(); k++)
					{
						auto nit = nodes.find(phi->getIncomingBlock(k));
						if (nit == nodes.end())
							continue;
						bool dup = false;
						for (auto &e : p.incoming)
							dup |= e.block == nit->second;
						if (!dup)
							p.incoming.push_back({ nit->second, val(phi->getIncomingValue(k)) });
					}
					cur->ir.phi.push_back(std::move(p));
					continue;
				}
				if (auto *br = dyn_cast<BranchInst>(in))
				{
					if (killed)
						break;
					if (br->isConditional())
					{
						auto *tn = nodes[br->getSuccessor(0)], *fnn = nodes[br->getSuccessor(1)];
						cur->ir.terminator.type = dxil_spv::Terminator::Type::Condition;
						cur->ir.terminator.conditional_id = val(br->getCondition());
						cur->ir.terminator.true_block = tn;
						cur->ir.terminator.false_block = fnn;
						cur->add_branch(tn);
						if (fnn != tn)
							cur->add_branch(fnn);
					}
					else
					{
						auto *d = nodes[br->getSuccessor(0)];
						cur->ir.terminator.type = dxil_spv::Terminator::Type::Branch;
						cur->ir.terminator.direct_block = d;
						cur->add_branch(d);
					}
					continue;
				}
				if (auto *ret = dyn_cast<ReturnInst>(in))
				{
					if (killed)
						break;
					Value *rv = ret->getReturnValue();
					if (rv)
					{
						spv::Id v = val(rv);
						bool rs = rv->getType()->getTypeID() == Type::TypeID::StructTyID;
						for (size_t k = 0; k < out_vars.size(); k++)
						{
							spv::Id e = v;
							if (rs)
							{
								auto *o = emit(spv::OpCompositeExtract, type(out_types[k]), { v });
								o->add_literal(uint32_t(k));
								e = o->id;
							}
							emit(spv::OpStore, 0, { out_vars[k], e }, 0);
						}
					}
					cur->ir.terminator.type = dxil_spv::Terminator::Type::Return;
					continue;
				}
				if (isa<UnreachableInst>(in))
				{
					if (!killed)
						cur->ir.terminator.type = dxil_spv::Terminator::Type::Unreachable;
					continue;
				}
				if (isa<SwitchInst>(in))
					return fail("switch not implemented");
				if (killed)
					continue;
				if (!inst(in, killed))
					return false;
			}
			if (killed)
				cur->ir.terminator.type = dxil_spv::Terminator::Type::Kill;
			if (!err.empty())
				return false;
		}

		TR("body");
		dxil_spv::CFGStructurizer structurizer(entry, pool, mod);
		if (!structurizer.run_structurizer())
			return fail("structurizer failed");
		TR("structurized");
		mod.emit_entry_point_function_body(structurizer);
		TR("emitted");
		dxil_spv::Vector<uint32_t> spirv;
		if (!mod.finalize_spirv(spirv))
			return fail("finalize_spirv failed");
		res->spirv.assign(spirv.begin(), spirv.end());
		return err.empty();
	}
};
} // namespace

Result convert(const uint8_t *bc, size_t size)
{
	Result r;
	TR("start");
	dxil_spv::begin_thread_allocator_context();
	{
		Conv c;
		c.res = &r;
		r.ok = c.run(bc, size);
		r.error = c.err;
	}
	dxil_spv::end_thread_allocator_context();
	return r;
}
} // namespace air2spv
