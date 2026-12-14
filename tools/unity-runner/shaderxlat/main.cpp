// shaderxlat: translates Unity's Direct3D 11 shader programs (DXBC) into GLSL ES 3.0 the way Unity's own GLES3
// shaders are written (one source with #ifdef VERTEX / #ifdef FRAGMENT), using Unity's HLSLcc.
//
// usage: shaderxlat <jobs.txt>
//   each line: <vertex.dxbc> TAB <fragment.dxbc> TAB <out prefix>
//   writes <out prefix>.glsl and <out prefix>.json (HLSLcc's reflection for both stages), or <out prefix>.err
// The DXBC must contain an RDEF chunk; Unity strips it, so the caller rebuilds one from Unity's parameter tables.
#include "hlslcc.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static bool ReadFile(const std::string& path, std::string& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss; ss << f.rdbuf(); out = ss.str();
    return true;
}

static std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 32) o += c; }
    return o;
}

struct Refl : HLSLccReflection
{
    std::ostringstream js, diag;
    bool first = true;
    std::string stage;
    void Sep() { if (!first) js << ",\n"; first = false; }
    void OnDiagnostics(const std::string& error, int line, bool isError) override
    { diag << (isError ? "error: " : "warning: ") << error << " (line " << line << ")\n"; }
    bool OnConstantBuffer(const std::string& name, size_t bufferSize, size_t memberCount) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"cb\",\"name\":\"" << Esc(name) << "\",\"size\":" << bufferSize << ",\"members\":" << memberCount << "}"; return true; }
    bool OnConstant(const std::string& name, int bindIndex, SHADER_VARIABLE_TYPE cType, int rows, int cols, bool isMatrix, int arraySize, bool isUsed) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"const\",\"name\":\"" << Esc(name) << "\",\"offset\":" << bindIndex << ",\"type\":" << (int)cType << ",\"rows\":" << rows << ",\"cols\":" << cols << ",\"matrix\":" << (isMatrix ? 1 : 0) << ",\"array\":" << arraySize << ",\"used\":" << (isUsed ? 1 : 0) << "}"; return true; }
    void OnConstantBufferBinding(const std::string& name, int bindIndex) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"cbbind\",\"name\":\"" << Esc(name) << "\",\"index\":" << bindIndex << "}"; }
    void OnTextureBinding(const std::string& name, int bindIndex, int samplerIndex, bool multisampled, HLSLCC_TEX_DIMENSION dim, bool isUAV) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"tex\",\"name\":\"" << Esc(name) << "\",\"index\":" << bindIndex << ",\"sampler\":" << samplerIndex << ",\"ms\":" << (multisampled ? 1 : 0) << ",\"dim\":" << (int)dim << ",\"uav\":" << (isUAV ? 1 : 0) << "}"; }
    void OnBufferBinding(const std::string& name, int bindIndex, bool isUAV) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"buf\",\"name\":\"" << Esc(name) << "\",\"index\":" << bindIndex << ",\"uav\":" << (isUAV ? 1 : 0) << "}"; }
    void OnInputBinding(const std::string& name, int bindIndex) override
    { Sep(); js << "{\"stage\":\"" << stage << "\",\"k\":\"input\",\"name\":\"" << Esc(name) << "\",\"index\":" << bindIndex << "}"; }
};

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: shaderxlat <jobs.txt> [flags-hex]\n"); return 2; }
    // Unity's GLES3 conventions: every constant buffer as plain uniforms, matrices as vec4 arrays named
    // hlslcc_mtx4x4<name>, inputs named in_<SEMANTIC><n>, textures with UNITY_LOCATION(n).
    unsigned int flags = HLSLCC_FLAG_GLOBAL_CONSTS_NEVER_IN_UBO | HLSLCC_FLAG_INOUT_SEMANTIC_NAMES |
        HLSLCC_FLAG_DISABLE_GLOBALS_STRUCT | HLSLCC_FLAG_TRANSLATE_MATRICES | HLSLCC_FLAG_FORCE_EXPLICIT_LOCATIONS |
        HLSLCC_FLAG_MOBILE_TARGET;
    if (argc > 2) flags = (unsigned int)strtoul(argv[2], nullptr, 16);
    std::ifstream jobs(argv[1]);
    std::string line; int ok = 0, failed = 0;
    while (std::getline(jobs, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        size_t t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
        std::string vsPath = line.substr(0, t1), psPath = line.substr(t1 + 1, t2 - t1 - 1), out = line.substr(t2 + 1);
        std::string vs, ps, err;
        if (!ReadFile(vsPath, vs) || !ReadFile(psPath, ps)) { err = "cannot read input"; }
        GlExtensions ext = {};
        HLSLccSamplerPrecisionInfo prec;
        // Textures of unknown precision come out lowp, so depth (and anything else read from a texture) loses most
        // of its bits: the screen-space shadow pass then reconstructs positions in coarse steps, which shows as
        // bands. Direct3D samples at full precision, so a first pass collects the texture names and the real
        // translation marks every one highp.
        if (err.empty())
        {
            GLSLCrossDependencyData d0; Refl r0; GLSLShader o0;
            for (const std::string* src : { &vs, &ps })
                TranslateHLSLFromMem(src->data(), flags, LANG_ES_300, &ext, &d0, prec, r0, &o0);
            std::string js = r0.js.str(); const std::string key = "\"k\":\"tex\",\"name\":\"";
            for (size_t p = js.find(key); p != std::string::npos; p = js.find(key, p + 1))
            {
                size_t b = p + key.size();
                prec[js.substr(b, js.find('"', b) - b)] = REFLECT_RESOURCE_PRECISION_HIGHP;
            }
        }
        GLSLCrossDependencyData deps;
        Refl refl;
        GLSLShader vsOut, psOut;
        if (err.empty())
        {
            refl.stage = "vertex";
            if (!TranslateHLSLFromMem(vs.data(), flags, LANG_ES_300, &ext, &deps, prec, refl, &vsOut)) err = "vertex translation failed\n" + refl.diag.str();
        }
        if (err.empty())
        {
            refl.stage = "fragment";
            if (!TranslateHLSLFromMem(ps.data(), flags, LANG_ES_300, &ext, &deps, prec, refl, &psOut)) err = "fragment translation failed\n" + refl.diag.str();
        }
        if (!err.empty())
        {
            std::ofstream(out + ".err") << err;
            failed++;
            continue;
        }
        std::ofstream g(out + ".glsl", std::ios::binary);
        g << "#ifdef VERTEX\n" << vsOut.sourceCode << "\n#endif\n#ifdef FRAGMENT\n" << psOut.sourceCode << "\n#endif\n";
        std::ofstream(out + ".json", std::ios::binary) << "[\n" << refl.js.str() << "\n]\n";
        ok++;
    }
    printf("translated %d, failed %d\n", ok, failed);
    return failed ? 1 : 0;
}
