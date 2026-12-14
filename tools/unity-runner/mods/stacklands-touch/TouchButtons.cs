// PortHub's touch buttons for Stacklands: a Stacklands mod (loaded by the game's own mod loader from Mods/<folder>,
// next to manifest.json) that adds three buttons for things only a keyboard or controller can otherwise do:
//   pause menu (Esc / Start), pause time (Space), snap cards to the grid (E).
// The buttons are copies of the game's own fold button (the small square button on the quests/ideas panel), so they
// have its look, sounds and colour themes, and they sit in a row under the time bar in the top-right corner.
// Calls only the game's public methods; no Harmony patches (they may not work on the phone's 32-bit Mono).
using System;
using UnityEngine;
using UnityEngine.UI;

namespace PortHub.StacklandsTouch
{
    public class TouchButtons : Mod
    {
        const float Size = 64f, Gap = 6f, Margin = 5f, TopBar = 60f;

        GameScreen screen;          // the GameScreen the buttons were added to
        Image pauseIcon;
        readonly System.Collections.Generic.List<Image> icons = new System.Collections.Generic.List<Image>();
        Sprite menuSprite, snapSprite;

        public override void Ready() { Debug.Log("[PortHub] touch buttons ready"); }

        void Update()
        {
            var gs = GameScreen.instance;
            if (gs == null || gs.MinimizeButton == null) return;
            if (screen != gs)
            {
                screen = gs;
                try { Build(gs); }
                catch (Exception e) { Debug.LogError("[PortHub] touch buttons: " + e); }
            }
            if (pauseIcon != null && WorldManager.instance != null && SpriteManager.instance != null)
            {
                var s = WorldManager.instance.SpeedUp == 0f ? SpriteManager.instance.Speed1 : SpriteManager.instance.Speed0;
                if (pauseIcon.sprite != s) pauseIcon.sprite = s;
            }
        }

        // The fold button's own icon is dark artwork under a light tint, while the speed icon in the time bar (the game's
        // pause/play sprites, white artwork) takes its dark colour from the colour theme. The icons here are white
        // artwork too, so they take the speed icon's colour, which follows the theme.
        void LateUpdate()
        {
            if (screen == null || screen.GameSpeedIcon == null) return;
            var c = screen.GameSpeedIcon.color;
            foreach (var icon in icons) if (icon != null) icon.color = c;
        }

        void Build(GameScreen gs)
        {
            icons.Clear();
            if (menuSprite == null) menuSprite = MakeSprite(MenuShape);
            if (snapSprite == null) snapSprite = MakeSprite(SnapShape);
            // Right to left: menu in the corner, then pause next to it, then snap.
            Add(gs, 0, "PortHubMenuButton", menuSprite, 20f, () => { if (WorldManager.instance != null) WorldManager.instance.TogglePause(); });
            pauseIcon = Add(gs, 1, "PortHubPauseButton", SpriteManager.instance != null ? SpriteManager.instance.Speed0 : null, 30f,
                () => { if (WorldManager.instance != null && WorldManager.instance.IsPlaying) GameScreen.instance.TimePause(); });
            Add(gs, 2, "PortHubSnapButton", snapSprite, 20f,
                () => { if (WorldManager.instance != null && WorldManager.instance.IsPlaying) WorldManager.instance.SnapCardsToGrid(); });
            Debug.Log("[PortHub] touch buttons added");
        }

        /// <summary>A copy of the game's fold button at slot [slot] (0 = top-right corner), returning its icon.</summary>
        Image Add(GameScreen gs, int slot, string name, Sprite icon, float inset, Action clicked)
        {
            var go = UnityEngine.Object.Instantiate(gs.MinimizeButton.gameObject, gs.transform, false);
            go.name = name;
            foreach (var info in go.GetComponents<ShowInfoBox>()) UnityEngine.Object.Destroy(info);
            var layout = go.GetComponent<LayoutElement>();
            if (layout != null) layout.ignoreLayout = true;

            var rt = (RectTransform)go.transform;
            rt.anchorMin = rt.anchorMax = rt.pivot = new Vector2(1f, 1f);
            rt.sizeDelta = new Vector2(Size, Size);
            rt.anchoredPosition = new Vector2(-Margin - slot * (Size + Gap), -Margin - TopBar - Gap);
            rt.localRotation = Quaternion.identity;
            rt.localScale = Vector3.one;

            var button = go.GetComponent<CustomButton>();
            button.navigation = new Navigation { mode = Navigation.Mode.None };
            button.Clicked += clicked;

            Image iconImage = null;
            var t = go.transform.Find("Icon");
            if (t != null)
            {
                t.localRotation = Quaternion.identity;
                t.localScale = Vector3.one;
                ((RectTransform)t).sizeDelta = new Vector2(-inset, -inset);
                iconImage = t.GetComponent<Image>();
                foreach (var c in t.GetComponents<Colorizer>()) UnityEngine.Object.Destroy(c);
                if (iconImage != null) { iconImage.sprite = icon; iconImage.preserveAspect = true; icons.Add(iconImage); }
            }
            go.SetActive(true);
            return iconImage;
        }

        // Icons are drawn here (white, tinted by the game's colour themes like its own icons): signed distances in a
        // 0..1 square, negative inside.
        delegate float Shape(float x, float y);

        static float Box(float x, float y, float cx, float cy, float hw, float hh, float r)
        {
            float dx = Math.Abs(x - cx) - hw + r, dy = Math.Abs(y - cy) - hh + r;
            float ox = Math.Max(dx, 0f), oy = Math.Max(dy, 0f);
            return (float)Math.Sqrt(ox * ox + oy * oy) + Math.Min(Math.Max(dx, dy), 0f) - r;
        }

        static float MenuShape(float x, float y)
        {
            float d = float.MaxValue;
            for (int i = 0; i < 3; i++) d = Math.Min(d, Box(x, y, 0.5f, 0.24f + i * 0.26f, 0.36f, 0.075f, 0.075f));
            return d;
        }

        static float SnapShape(float x, float y)
        {
            float d = float.MaxValue;
            for (int i = 0; i < 2; i++)
                for (int j = 0; j < 2; j++)
                    d = Math.Min(d, Box(x, y, 0.29f + i * 0.42f, 0.29f + j * 0.42f, 0.17f, 0.17f, 0.05f));
            return d;
        }

        static Sprite MakeSprite(Shape shape)
        {
            const int n = 96;
            var tex = new Texture2D(n, n, TextureFormat.RGBA32, false);
            var px = new Color32[n * n];
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++)
                {
                    float d = shape((x + 0.5f) / n, (y + 0.5f) / n) * n;   // in pixels
                    byte a = (byte)(Math.Max(0f, Math.Min(1f, 0.5f - d)) * 255f);
                    px[y * n + x] = new Color32(255, 255, 255, a);
                }
            tex.SetPixels32(px);
            tex.Apply(false, true);
            return Sprite.Create(tex, new Rect(0, 0, n, n), new Vector2(0.5f, 0.5f), 100f);
        }
    }
}
