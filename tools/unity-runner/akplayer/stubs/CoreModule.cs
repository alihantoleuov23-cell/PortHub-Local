// Reference stub of UnityEngine.CoreModule: only the names PortHub's sound player calls, so it can be compiled
// without Unity's or the game's files. Never shipped or loaded: at run time the game's real UnityEngine.CoreModule
// (same name, version 0.0.0.0, no strong name) is used.
namespace UnityEngine
{
    public class Object
    {
        public static void Destroy(Object obj) { }
        public static void DontDestroyOnLoad(Object target) { }
        public static bool operator ==(Object x, Object y) { return false; }
        public static bool operator !=(Object x, Object y) { return false; }
        public override bool Equals(object other) { return false; }
        public override int GetHashCode() { return 0; }
    }
    public struct Vector3 { public float x, y, z; }
    public class Component : Object { }
    public class Behaviour : Component { }
    public class MonoBehaviour : Behaviour { }

    public sealed class GameObject : Object
    {
        public GameObject(string name) { }
        public T AddComponent<T>() where T : Component { return null; }
    }

    public sealed class Application
    {
        public static string persistentDataPath { get { return null; } }
    }

    public sealed class Debug
    {
        public static void Log(object message) { }
        public static void LogError(object message) { }
    }
}
