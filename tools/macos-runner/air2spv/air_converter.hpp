// AIR -> SPIR-V converter interface.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>

namespace air2spv
{
struct Binding { int kind; int index; int set; int binding; }; // kind: 0 buffer, 1 texture, 2 sampler
// Reflection, as Metal's MTLArgument / MTLVertexAttribute report it (all declared arguments, used or not).
struct Member { uint32_t offset, size, count; std::string type_name, name; };   // count 0 = not an array
struct Arg { int kind; int index; std::string name, type_name; uint32_t size, align; int access; std::vector<Member> members; }; // access: 0 read, 1 rw, 2 write
struct Attr { int location; std::string name, type_name; };
struct Result
{
	bool ok = false;
	std::string error;
	std::vector<uint32_t> spirv;
	int stage = 0;                 // 0 vertex, 1 fragment
	std::string entry;             // AIR function name (MTLLibrary newFunctionWithName:)
	std::vector<Binding> bindings;
	std::vector<Arg> args;
	std::vector<Attr> attrs;
};
// Returns the bitcode inside a metallib / wrapper; out = list of (pointer,size) modules.
bool split_metallib(const uint8_t *data, size_t size, std::vector<std::pair<const uint8_t *, size_t>> &modules);
// Parse only (diagnostics): returns false + message if the reader cannot handle the module.
bool parse_only(const uint8_t *bc, size_t size, std::string &summary);
Result convert(const uint8_t *bc, size_t size);
}
