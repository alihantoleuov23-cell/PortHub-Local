// Reference stub of Stacklands' GameScripts.dll: only the names the touch mod uses, with the same signatures, so the
// mod can be compiled without the game's files. Never shipped or loaded: at run time the game's own GameScripts is used.
using System;
using UnityEngine;

public class Mod : MonoBehaviour { public virtual void Ready() { } }
public class CustomButton : UnityEngine.UI.Selectable { public event Action Clicked; void Use() { Clicked(); } }
public class ShowInfoBox : MonoBehaviour { }
public class SpriteManager : MonoBehaviour { public static SpriteManager instance; public Sprite Speed0, Speed1; }
public class GameScreen : MonoBehaviour { public static GameScreen instance; public CustomButton MinimizeButton; public UnityEngine.UI.Image GameSpeedIcon; public void TimePause() { } }
public class Colorizer : MonoBehaviour { }
public class WorldManager : MonoBehaviour
{
    public static WorldManager instance;
    public float SpeedUp;
    public bool IsPlaying { get { return false; } }
    public void TogglePause() { }
    public void SnapCardsToGrid() { }
}
