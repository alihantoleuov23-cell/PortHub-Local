using System;
using Godot;
using HarmonyLib;
using MegaCrit.Sts2.Core.Nodes.Screens.MainMenu;

namespace PortHubDisclaimerFit;

/// <summary>
/// On phone screens the "What's Early Access?" text runs past both sides of its panel: the text box is laid out
/// in fixed pixels for 1680x1080 (and the Android compat pack only widens it). This keeps the text inside the
/// panel: the box is pinned to the panel with padding, every label word-wraps to that width, and if the wrapped
/// text then runs into the Proceed button, the block is scaled down to fit. It only touches this one screen.
///
/// The game's mod loader calls Harmony.PatchAll on this assembly (no ModInitializer), which applies this.
/// </summary>
[HarmonyPatch(typeof(NEarlyAccessDisclaimer), nameof(NEarlyAccessDisclaimer._Ready))]
public static class DisclaimerFitPatch
{
    /// Share of the panel's width kept clear on each side of the text.
    private const float SidePadding = 0.10f;

    // Run after any other postfix (the compat pack's own anchor fix), so this layout wins.
    [HarmonyPostfix]
    [HarmonyPriority(Priority.Last)]
    public static void Postfix(NEarlyAccessDisclaimer __instance)
    {
        try
        {
            var image = __instance.GetNodeOrNull<Control>("Image");
            var box = image?.GetNodeOrNull<Control>("VBoxContainer");
            if (box == null)
            {
                GD.Print("[PortHubDisclaimerFit] layout not found; leaving the screen as it is");
                return;
            }

            box.AnchorLeft = SidePadding;
            box.AnchorRight = 1f - SidePadding;
            box.OffsetLeft = 0f;
            box.OffsetRight = 0f;
            box.CustomMinimumSize = new Vector2(0f, box.CustomMinimumSize.Y);
            Wrap(box);

            // Sizes settle after a frame; then make sure the text clears the Proceed button.
            __instance.GetTree().ProcessFrame += Once(() => FitHeight(__instance, image, box));
            GD.Print("[PortHubDisclaimerFit] text pinned inside the panel and wrapped");
        }
        catch (Exception e)
        {
            GD.PrintErr($"[PortHubDisclaimerFit] {e.Message}");
        }
    }

    /// Every label under [node] wraps to its parent's width instead of forcing it wider.
    private static void Wrap(Node node)
    {
        foreach (var child in node.GetChildren())
        {
            if (child is Control c)
            {
                c.CustomMinimumSize = new Vector2(0f, c.CustomMinimumSize.Y);
                c.SizeFlagsHorizontal |= Control.SizeFlags.Fill;
            }
            switch (child)
            {
                case RichTextLabel r:
                    r.AutowrapMode = TextServer.AutowrapMode.WordSmart;
                    r.FitContent = true;
                    r.ScrollActive = false;
                    break;
                case Label l:
                    l.AutowrapMode = TextServer.AutowrapMode.WordSmart;
                    l.ClipText = false;
                    break;
            }
            Wrap(child);
        }
    }

    private static void FitHeight(Control screen, Control image, Control box)
    {
        if (!GodotObject.IsInstanceValid(box) || !GodotObject.IsInstanceValid(image)) return;
        var rect = box.GetGlobalRect();
        // The lowest the text may reach: the top of the Proceed button if it's below the text, else the panel's bottom.
        float limit = image.GetGlobalRect().End.Y;
        foreach (var node in screen.FindChildren("*", "", true, false))
        {
            if (node is BaseButton b && b.IsVisibleInTree())
            {
                var top = b.GetGlobalRect().Position.Y;
                if (top > rect.Position.Y && top < limit) limit = top;
            }
        }
        float room = limit - rect.Position.Y - 8f;
        if (rect.Size.Y <= room || room <= 0f) return;
        float scale = Mathf.Clamp(room / rect.Size.Y, 0.6f, 1f);
        box.PivotOffset = new Vector2(box.Size.X / 2f, 0f);
        box.Scale = new Vector2(scale, scale);
        GD.Print($"[PortHubDisclaimerFit] text scaled to {scale:F2} to clear the button");
    }

    /// A ProcessFrame handler that runs [action] on the next frame only.
    private static Action Once(Action action)
    {
        var done = false;
        return () =>
        {
            if (done) return;
            done = true;
            action();
        };
    }
}
