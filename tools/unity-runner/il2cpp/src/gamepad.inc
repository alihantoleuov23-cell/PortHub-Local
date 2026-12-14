// ---------------- Android gamepad for a Windows-built Input System ----------------
// The Windows build of Unity.InputSystem has no AndroidGamepad layout, so the pads Unity's Android backend reports
// ("Android" / "AndroidGameController", state format 'AGC ') are ignored. This registers an equivalent layout as
// JSON right after InputSystem.RunInitializeInPlayer; the Input System then re-checks the devices it skipped.
// AGC state: 220 button bits indexed by Android key code (7 uints), then 48 floats indexed by Android axis.
static const char gamepad_fmt[] =
"{\"name\":\"PortHubAndroidGamepad\",\"extend\":\"Gamepad\",\"format\":\"AGC \",\"controls\":["
"{\"name\":\"dpad\",\"offset\":0,\"bit\":0,\"sizeInBits\":32,\"format\":\"BIT\"},"
"{\"name\":\"dpad/up\",\"offset\":0,\"bit\":19,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"dpad/down\",\"offset\":0,\"bit\":20,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"dpad/left\",\"offset\":0,\"bit\":21,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"dpad/right\",\"offset\":0,\"bit\":22,\"format\":\"BIT\",\"sizeInBits\":1},"
"%s"
"{\"name\":\"leftShoulder\",\"offset\":12,\"bit\":6,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"rightShoulder\",\"offset\":12,\"bit\":7,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"leftStickPress\",\"offset\":12,\"bit\":10,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"rightStickPress\",\"offset\":12,\"bit\":11,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"start\",\"offset\":12,\"bit\":12,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"select\",\"offset\":12,\"bit\":13,\"format\":\"BIT\",\"sizeInBits\":1},"
"{\"name\":\"leftStick\",\"offset\":28,\"format\":\"VEC2\",\"sizeInBits\":64},"
"{\"name\":\"leftStick/x\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"leftStick/y\",\"offset\":4,\"format\":\"FLT\",\"parameters\":\"invert\"},"
"{\"name\":\"leftStick/left\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"leftStick/right\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"leftStick/up\",\"offset\":4,\"format\":\"FLT\",\"parameters\":\"invert,clamp=1,clampMin=-1.0,clampMax=0.0\"},"
"{\"name\":\"leftStick/down\",\"offset\":4,\"format\":\"FLT\",\"parameters\":\"invert=false,clamp=1,clampMin=0,clampMax=1.0\"},"
"{\"name\":\"rightStick\",\"offset\":72,\"format\":\"VEC2\",\"sizeInBits\":128},"
"{\"name\":\"rightStick/x\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"rightStick/y\",\"offset\":12,\"format\":\"FLT\",\"parameters\":\"invert\"},"
"{\"name\":\"rightStick/left\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"rightStick/right\",\"offset\":0,\"format\":\"FLT\"},"
"{\"name\":\"rightStick/up\",\"offset\":12,\"format\":\"FLT\",\"parameters\":\"invert,clamp=1,clampMin=-1.0,clampMax=0.0\"},"
"{\"name\":\"rightStick/down\",\"offset\":12,\"format\":\"FLT\",\"parameters\":\"invert=false,clamp=1,clampMin=0,clampMax=1.0\"},"
"{\"name\":\"leftTrigger\",\"offset\":120,\"format\":\"FLT\",\"parameters\":\"clamp=1,clampMin=0,clampMax=1.0\"},"
"{\"name\":\"rightTrigger\",\"offset\":116,\"format\":\"FLT\",\"parameters\":\"clamp=1,clampMin=0,clampMax=1.0\"}"
"]}";

static u64 find_method(u64 k, const char* name, int argc, const char* p0type)
{
    u64 iter = 0, m;
    while ((m = C(il2cpp_class_get_methods, 2, k, (u64)&iter)))
    {
        if (strcmp((char*)C(il2cpp_method_get_name, 1, m), name)) continue;
        if ((int)C(il2cpp_method_get_param_count, 1, m) != argc) continue;
        if (p0type)
        {
            char* tn = (char*)C(il2cpp_type_get_name, 1, C(il2cpp_method_get_param, 2, m, (u64)0));
            int ok = tn && !strcmp(tn, p0type); if (tn) C(il2cpp_free, 1, (u64)tn);
            if (!ok) continue;
        }
        return m;
    }
    return 0;
}
static u64 invoke(u64 m, u64 obj, void** params, const char* what)
{
    u64 exc = 0;
    u64 r = C(il2cpp_runtime_invoke, 4, m, obj, (u64)params, (u64)&exc);
    if (exc) LOG("input: %s threw", what);
    return exc ? (u64)-1 : r;
}
static void set_field(u64 k, uint8_t* base, const char* name, u64 val)
{
    u64 iter = 0, f;
    while ((f = C(il2cpp_class_get_fields, 2, k, (u64)&iter)))
        if (!strcmp((char*)C(il2cpp_field_get_name, 1, f), name)) { *(u64*)(base + C(il2cpp_field_get_offset, 1, f) - 16) = val; return; }
    LOG("input: no field %s", name);
}
// Face buttons: A, B, X, Y are Android key codes 96, 97, 99, 100 (bits 0, 1, 3, 4 of the uint at offset 12).
// pad=gamepad (default): the standard positions (A = buttonSouth). pad=incontrol: rotated for games that read
// InControl's Action1-4 from buttonWest/North/East/South (NewUnityInputDevice.Update), so A, B, X, Y become those.
#define FACE(n, b) "{\"name\":\"" n "\",\"offset\":12,\"bit\":" #b ",\"format\":\"BIT\",\"sizeInBits\":1},"
static const char face_std[] = FACE("buttonSouth", 0) FACE("buttonEast", 1) FACE("buttonWest", 3) FACE("buttonNorth", 4);
static const char face_incontrol[] = FACE("buttonWest", 0) FACE("buttonNorth", 1) FACE("buttonEast", 3) FACE("buttonSouth", 4);
const char* loader_cfg(const char* key);
int loader_trace(const char* what, char* filter, size_t fcap);
static void register_android_gamepad(void)
{
    const char* pad = loader_cfg("pad");
    static char gamepad_json[sizeof gamepad_fmt + sizeof face_std];
    snprintf(gamepad_json, sizeof gamepad_json, gamepad_fmt, pad && !strcmp(pad, "incontrol") ? face_incontrol : face_std);
    u64 is = find_class("UnityEngine.InputSystem.InputSystem");
    u64 dk = find_class("UnityEngine.InputSystem.Layouts.InputDeviceDescription");
    u64 mk = find_class("UnityEngine.InputSystem.Layouts.InputDeviceMatcher");
    if (!is || !dk || !mk) { LOG("input: classes not found (%llx %llx %llx)", (unsigned long long)is, (unsigned long long)dk, (unsigned long long)mk); return; }
    u64 reg = find_method(is, "RegisterLayout", 3, "System.String");
    u64 regm = find_method(is, "RegisterLayoutMatcher", 2, "System.String");
    u64 fromdesc = find_method(mk, "FromDeviceDescription", 1, NULL);
    if (!reg || !regm || !fromdesc) { LOG("input: methods not found"); return; }
    u64 json = C(il2cpp_string_new, 1, (u64)gamepad_json), name = C(il2cpp_string_new, 1, (u64)"PortHubAndroidGamepad");
    uint8_t nomatch[64] = {0};
    void* a1[] = {(void*)json, (void*)name, nomatch};
    if (invoke(reg, 0, a1, "RegisterLayout") == (u64)-1) return;
    uint8_t desc[128] = {0};
    set_field(dk, desc, "m_InterfaceName", C(il2cpp_string_new, 1, (u64)"Android"));
    set_field(dk, desc, "m_DeviceClass", C(il2cpp_string_new, 1, (u64)"AndroidGameController"));
    void* a2[] = {desc};
    u64 boxed = invoke(fromdesc, 0, a2, "FromDeviceDescription");
    if (!boxed || boxed == (u64)-1) return;
    void* a3[] = {(void*)name, (void*)C(il2cpp_object_unbox, 1, boxed)};
    if (invoke(regm, 0, a3, "RegisterLayoutMatcher") == (u64)-1) return;
    LOG("input: registered PortHubAndroidGamepad for Android game controllers");
}

static int bool_prop(u64 obj, const char* prop)
{
    u64 m = find_method(C(il2cpp_object_get_class, 1, obj), prop, 0, NULL);
    if (!m) { u64 k = C(il2cpp_object_get_class, 1, obj); while (!m && (k = C(il2cpp_class_get_parent, 1, k))) m = find_method(k, prop, 0, NULL); }
    if (!m) return -2;
    u64 b = invoke(m, obj, NULL, prop);
    return (b && b != (u64)-1) ? *(uint8_t*)C(il2cpp_object_unbox, 1, b) : -1;
}
static u64 obj_prop(u64 obj, const char* prop)
{
    u64 k = C(il2cpp_object_get_class, 1, obj), m = 0;
    while (k && !(m = find_method(k, prop, 0, NULL))) k = C(il2cpp_class_get_parent, 1, k);
    return m ? invoke(m, obj, NULL, prop) : 0;
}
static void log_pads(void)
{
    u64 gk = find_class("UnityEngine.InputSystem.Gamepad");
    static u64 all; if (!all) all = find_method(gk, "get_all", 0, NULL);
    u64 boxed = invoke(all, 0, NULL, "Gamepad.all");
    if (!boxed || boxed == (u64)-1) return;
    uint8_t* ra = (uint8_t*)C(il2cpp_object_unbox, 1, boxed);
    u64 arr = *(u64*)ra; int start = *(int*)(ra + 8), len = *(int*)(ra + 12);
    char line[256]; int k = 0;
    for (int i = 0; i < len && arr; i++)
    {
        u64 pad = *(u64*)(arr + 32 + 8 * (start + i));
        u64 south = obj_prop(pad, "get_buttonSouth"), dpad = obj_prop(pad, "get_dpad"), down = dpad ? obj_prop(dpad, "get_down") : 0;
        if (i == len - 1)
        {
            u64 ac = obj_prop(pad, "get_allControls");
            if (ac && ac != (u64)-1)
            {
                uint8_t* r2 = (uint8_t*)C(il2cpp_object_unbox, 1, ac);
                u64 a2 = *(u64*)r2; int s2 = *(int*)(r2 + 8), n2 = *(int*)(r2 + 12);
                static u64 isp; u64 bk = find_class("UnityEngine.InputSystem.Controls.ButtonControl");
                if (!isp) isp = find_method(bk, "get_isPressed", 0, NULL);
                for (int j = 0; j < n2 && a2; j++)
                {
                    u64 c = *(u64*)(a2 + 32 + 8 * (s2 + j));
                    if (!C(il2cpp_class_is_subclass_of, 3, C(il2cpp_object_get_class, 1, c), bk, 0) && C(il2cpp_object_get_class, 1, c) != bk) continue;
                    u64 b = invoke(isp, c, NULL, "isPressed");
                    if (b && b != (u64)-1 && *(uint8_t*)C(il2cpp_object_unbox, 1, b))
                    {
                        u64 p = obj_prop(c, "get_path");
                        if (p && p != (u64)-1) { int n = (int)C(il2cpp_string_length, 1, p); uint16_t* u = (uint16_t*)C(il2cpp_string_chars, 1, p); k += snprintf(line + k, sizeof line - k, " {"); for (int q = 0; q < n && k < 230; q++) line[k++] = (char)u[q]; k += snprintf(line + k, sizeof line - k, "}"); }
                    }
                }
            }
        }
        k += snprintf(line + k, sizeof line - k, " pad%d S=%d Ddown=%d", i, south ? bool_prop(south, "get_isPressed") : -3, down ? bool_prop(down, "get_isPressed") : -3);
    }
    LOG("input:%s", line);
}
static void log_devices(void)
{
    static u64 getdev, getname;
    u64 is = find_class("UnityEngine.InputSystem.InputSystem");
    if (!getdev) getdev = find_method(is, "get_devices", 0, NULL);
    if (!getname) getname = find_method(find_class("UnityEngine.InputSystem.InputControl"), "ToString", 0, NULL);
    u64 boxed = invoke(getdev, 0, NULL, "get_devices");
    if (!boxed || boxed == (u64)-1) return;
    uint8_t* ra = (uint8_t*)C(il2cpp_object_unbox, 1, boxed);   // ReadOnlyArray: T[] array, int start, int length
    u64 arr = *(u64*)ra; int start = *(int*)(ra + 8), len = *(int*)(ra + 12);
    LOG("input: %d devices", len);
    for (int i = 0; i < len && arr; i++)
    {
        u64 dev = *(u64*)(arr + 32 + 8 * (start + i));
        u64 s = invoke(getname, dev, NULL, "ToString");
        if (s && s != (u64)-1) { char* u = (char*)C(il2cpp_string_chars, 1, s); int n = (int)C(il2cpp_string_length, 1, s); char b[128]; int k = 0; for (int j = 0; j < n && k < 127; j++) b[k++] = (char)((uint16_t*)u)[j]; b[k] = 0; LOG("input:   %s", b); }
    }
}

EXPORT void* il2cpp_runtime_invoke(void* m, void* obj, void** params, void** exc)
{
    if (!m) { if (exc) *exc = NULL; return NULL; }   // stripped Android-only engine callback
    u64 r = fwd(I_il2cpp_runtime_invoke, (u64)m, (u64)obj, (u64)params, (u64)exc, 0, 0, 0, 0);
    static int done, calls;
    static int dbg = -1; if (done && dbg < 0) dbg = loader_trace("input", NULL, 0);
    if (done && dbg && ++calls % 2000 == 0 && calls < 40000) log_devices();
    if (done && dbg && calls % 150 == 0 && calls > 20000 && calls < 400000) log_pads();
    if (!done)
    {
        const char* n = (const char*)C(il2cpp_method_get_name, 1, (u64)m);
        if (n && !strcmp(n, "RunInitializeInPlayer")) { done = 1; register_android_gamepad(); }
    }
    return (void*)r;
}
