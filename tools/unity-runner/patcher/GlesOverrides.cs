// Hand-written GLES 3.0 programs for shaders whose D3D11 programs can't be translated.
// Each replaces every variant of the named shader: GLSL in the translator's layout (VERTEX and FRAGMENT sections)
// plus the reflection the translator would have written.
static class GlesOverrides
{
    const string Head = """
#define HLSLCC_ENABLE_UNIFORM_BUFFERS 1
#if HLSLCC_ENABLE_UNIFORM_BUFFERS
#define UNITY_UNIFORM
#else
#define UNITY_UNIFORM uniform
#endif
#define UNITY_SUPPORTS_UNIFORM_LOCATION 1
#if UNITY_SUPPORTS_UNIFORM_LOCATION
#define UNITY_LOCATION(x) layout(location = x)
#define UNITY_BINDING(x) layout(binding = x, std140)
#else
#define UNITY_LOCATION(x)
#define UNITY_BINDING(x) layout(std140)
#endif

""";

    // Megabonk's instanced grass. The D3D11 version reads each blade's transform from a StructuredBuffer by
    // SV_InstanceID (drawn with DrawMeshInstancedIndirect). Here the loader's ComputeBuffer stand-in (computeBuffers=cpu)
    // puts that buffer in _InstanceTex (RGBA32F, 1024 texels a row, one 4x4 column-major matrix per 4 texels) and
    // draws with DrawMeshInstancedProcedural. Same wind, render distance cut-off and bottom-to-top tint as the original.
    const string GrassGlsl = "#ifdef VERTEX\n#version 300 es\n\n" + Head + """
uniform 	vec4 _Time;
uniform 	vec4 hlslcc_mtx4x4unity_MatrixVP[4];
uniform 	float _WindStrength;
uniform 	float _WindSpeed;
uniform 	float _WindFrequency;
uniform 	float _RenderDistance;
uniform 	vec4 _PlayerPos;
UNITY_LOCATION(1) uniform highp sampler2D _InstanceTex;
in highp vec3 in_POSITION0;
in highp vec2 in_TEXCOORD0;
out highp vec3 vs_TEXCOORD0;
highp vec4 column(int i) { return texelFetch(_InstanceTex, ivec2(i & 1023, i >> 10), 0); }
void main()
{
    int b = gl_InstanceID * 4;
    highp vec4 w = column(b) * in_POSITION0.x + column(b + 1) * in_POSITION0.y + column(b + 2) * in_POSITION0.z + column(b + 3);
    if (distance(w.xz, _PlayerPos.xz) > _RenderDistance)
    {
        gl_Position = vec4(0.0);
        vs_TEXCOORD0 = vec3(0.0);
        return;
    }
    float t = _WindSpeed * _Time.y;
    float s = sin(w.x * _WindFrequency + t) * cos(w.z * _WindFrequency + t) * _WindStrength;
    float h = clamp((in_POSITION0.y - 0.3) * 1.428571, 0.0, 1.0);
    h = h * h * (3.0 - 2.0 * h);
    w.xz += vec2(s * h);
    gl_Position = hlslcc_mtx4x4unity_MatrixVP[0] * w.x + hlslcc_mtx4x4unity_MatrixVP[1] * w.y + hlslcc_mtx4x4unity_MatrixVP[2] * w.z + hlslcc_mtx4x4unity_MatrixVP[3];
    vs_TEXCOORD0 = vec3(in_TEXCOORD0, in_POSITION0.y);
    return;
}

#endif
#ifdef FRAGMENT
#version 300 es

precision highp float;
precision highp int;
""" + "\n" + Head + """
uniform 	float _Cutoff;
uniform 	vec4 _BottomColor;
uniform 	vec4 _TopColor;
UNITY_LOCATION(0) uniform highp sampler2D _MainTex;
in highp vec3 vs_TEXCOORD0;
layout(location = 0) out highp vec4 SV_Target0;
void main()
{
    highp vec4 c = texture(_MainTex, vs_TEXCOORD0.xy);
    if (c.w - _Cutoff < 0.0) discard;
    SV_Target0.xyz = c.xyz * mix(_BottomColor.xyz, _TopColor.xyz, vs_TEXCOORD0.z);
    SV_Target0.w = c.w;
    return;
}

#endif
""";

    const string GrassJson = """
[
{"stage":"vertex","k":"const","name":"_Time","offset":0,"type":3,"rows":1,"cols":4,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"unity_MatrixVP","offset":0,"type":3,"rows":4,"cols":4,"matrix":1,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"_WindStrength","offset":0,"type":3,"rows":1,"cols":1,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"_WindSpeed","offset":0,"type":3,"rows":1,"cols":1,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"_WindFrequency","offset":0,"type":3,"rows":1,"cols":1,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"_RenderDistance","offset":0,"type":3,"rows":1,"cols":1,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"const","name":"_PlayerPos","offset":0,"type":3,"rows":1,"cols":4,"matrix":0,"array":0,"used":1},
{"stage":"vertex","k":"tex","name":"_InstanceTex","index":1,"sampler":1,"ms":0,"dim":2,"uav":0},
{"stage":"fragment","k":"const","name":"_Cutoff","offset":0,"type":3,"rows":1,"cols":1,"matrix":0,"array":0,"used":1},
{"stage":"fragment","k":"const","name":"_BottomColor","offset":0,"type":3,"rows":1,"cols":4,"matrix":0,"array":0,"used":1},
{"stage":"fragment","k":"const","name":"_TopColor","offset":0,"type":3,"rows":1,"cols":4,"matrix":0,"array":0,"used":1},
{"stage":"fragment","k":"tex","name":"_MainTex","index":0,"sampler":0,"ms":0,"dim":2,"uav":0}
]
""";

    public static (string glsl, string json)? For(string shader) => shader switch
    {
        "Custom/GrassShaderOptimized" => (GrassGlsl, GrassJson),
        _ => null,
    };
}
