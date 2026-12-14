// Reference stub of UnityEngine.UI (Unity's uGUI package): only the names the touch mod uses. Never shipped or loaded.
[assembly: System.Reflection.AssemblyVersion("1.0.0.0")]
namespace UnityEngine.UI
{
    public class Graphic : MonoBehaviour { public Color color { get { return default(Color); } set { } } }
    public class MaskableGraphic : Graphic { }
    public class Image : MaskableGraphic
    {
        public Sprite sprite { get { return null; } set { } }
        public bool preserveAspect { set { } }
    }
    public class LayoutElement : MonoBehaviour { public bool ignoreLayout { set { } } }
    public struct Navigation
    {
        public enum Mode { None = 0 }
        int m;
        public Mode mode { set { m = (int)value; } }
    }
    public class Selectable : MonoBehaviour { public Navigation navigation { set { } } }
}
