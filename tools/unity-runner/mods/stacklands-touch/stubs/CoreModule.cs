// Reference stub of UnityEngine.CoreModule: only the names the touch mod uses, so it can be compiled without Unity's
// or the game's files. Never shipped or loaded: at run time the game's real UnityEngine.CoreModule is used.
namespace UnityEngine
{
    public class Object
    {
        public string name { set { } }
        public static T Instantiate<T>(T original, Transform parent, bool instantiateInWorldSpace) where T : Object { return null; }
        public static void Destroy(Object obj) { }
        public static bool operator ==(Object x, Object y) { return false; }
        public static bool operator !=(Object x, Object y) { return false; }
        public override bool Equals(object o) { return false; }
        public override int GetHashCode() { return 0; }
    }
    public class Component : Object
    {
        public GameObject gameObject { get { return null; } }
        public Transform transform { get { return null; } }
        public T GetComponent<T>() { return default(T); }
        public T[] GetComponents<T>() { return null; }
    }
    public class Behaviour : Component { }
    public class MonoBehaviour : Behaviour { }
    public sealed class GameObject : Object
    {
        public Transform transform { get { return null; } }
        public T GetComponent<T>() { return default(T); }
        public T[] GetComponents<T>() { return null; }
        public void SetActive(bool value) { }
    }
    public class Transform : Component
    {
        public Quaternion localRotation { set { } }
        public Vector3 localScale { set { } }
        public Transform Find(string n) { return null; }
    }
    public sealed class RectTransform : Transform
    {
        public Vector2 anchorMin { set { } }
        public Vector2 anchorMax { set { } }
        public Vector2 pivot { set { } }
        public Vector2 sizeDelta { set { } }
        public Vector2 anchoredPosition { set { } }
    }
    public struct Vector2 { public float x, y; public Vector2(float x, float y) { this.x = x; this.y = y; } }
    public struct Vector3 { public float x, y, z; public static Vector3 one { get { return default(Vector3); } } }
    public struct Quaternion { public float x, y, z, w; public static Quaternion identity { get { return default(Quaternion); } } }
    public struct Rect { public float x, y, w, h; public Rect(float x, float y, float width, float height) { this.x = x; this.y = y; w = width; h = height; } }
    public struct Color { public float r, g, b, a; }
    public struct Color32 { public byte r, g, b, a; public Color32(byte r, byte g, byte b, byte a) { this.r = r; this.g = g; this.b = b; this.a = a; } }
    public enum TextureFormat { RGBA32 = 4 }
    public class Texture : Object { }
    public sealed class Texture2D : Texture
    {
        public Texture2D(int width, int height, TextureFormat textureFormat, bool mipChain) { }
        public void SetPixels32(Color32[] colors) { }
        public void Apply(bool updateMipmaps, bool makeNoLongerReadable) { }
    }
    public sealed class Sprite : Object
    {
        public static Sprite Create(Texture2D texture, Rect rect, Vector2 pivot, float pixelsPerUnit) { return null; }
    }
    public sealed class Debug
    {
        public static void Log(object message) { }
        public static void LogError(object message) { }
    }
}
