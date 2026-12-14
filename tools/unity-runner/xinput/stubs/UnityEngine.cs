// Reference stub of Unity 5's UnityEngine.dll: only the names PortHub.XInput calls, so it can be compiled without
// Unity's or the game's files. Never shipped or loaded: at run time the game's real UnityEngine is used.
[assembly: System.Reflection.AssemblyVersion("0.0.0.0")]
namespace UnityEngine
{
    public enum KeyCode { JoystickButton0 = 330 }

    public sealed class Input
    {
        public static bool GetKey(KeyCode key) { return false; }
        public static float GetAxisRaw(string axisName) { return 0; }
        public static string[] GetJoystickNames() { return null; }
    }

    public sealed class Time
    {
        public static int frameCount { get { return 0; } }
    }

    public sealed class Debug
    {
        public static void Log(object message) { }
    }
}
