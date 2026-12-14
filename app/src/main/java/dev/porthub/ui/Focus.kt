package dev.porthub.ui

import androidx.compose.foundation.border
import androidx.compose.foundation.focusable
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.onKeyEvent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow

/**
 * A bright outline (and a slight lift) on whatever the D-pad is on, so a controller user can see where they are.
 * Works on wrappers too: it lights up when anything inside has focus.
 */
fun Modifier.focusRing(shape: Shape = RoundedCornerShape(12.dp), width: Dp = 3.dp, scale: Float = 1f): Modifier = composed {
    var focused by remember { mutableStateOf(false) }
    val color = MaterialTheme.colorScheme.primary
    this
        .onFocusChanged { focused = it.hasFocus }
        .graphicsLayer { if (focused && scale != 1f) { scaleX = scale; scaleY = scale } }
        .border(width, if (focused) color else Color.Transparent, shape)
}

/**
 * In touch mode Compose won't focus clickable things, so a screen opened by touch has nothing for the D-pad to start
 * from and its first press lands on whatever is first. This makes the screen itself hold focus (via [requester]) and
 * hand it to the right control, through [onEnter], at the first D-pad or A press.
 */
fun Modifier.dpadEntry(requester: FocusRequester, onEnter: () -> Unit): Modifier = composed {
    var self by remember { mutableStateOf(false) }
    this
        .focusRequester(requester)
        .onFocusChanged { self = it.isFocused }
        .onKeyEvent { e ->
            if (self && e.type == KeyEventType.KeyDown && e.key in entryKeys) { onEnter(); true } else false
        }
        .focusable()
}

private val entryKeys = setOf(Key.DirectionUp, Key.DirectionDown, Key.DirectionLeft, Key.DirectionRight, Key.DirectionCenter, Key.ButtonA, Key.Enter)

/** Controller buttons the screens act on, from key events (and analog triggers, via MainActivity). */
object Gamepad {
    enum class Button { L1, R1, L2, R2, X, Y, SELECT, START }

    private val _triggers = MutableSharedFlow<Int>(extraBufferCapacity = 4)
    /** -1 for L2, 1 for R2, from Xbox-style pads whose triggers are axes. */
    val triggers: SharedFlow<Int> = _triggers
    fun trigger(dir: Int) { _triggers.tryEmit(dir) }

    /** The button a key-down is, or null. Key-ups and other keys are null. */
    fun button(e: KeyEvent): Button? {
        if (e.type != KeyEventType.KeyDown) return null
        return when (e.key) {
            Key.ButtonL1 -> Button.L1
            Key.ButtonR1 -> Button.R1
            Key.ButtonL2 -> Button.L2
            Key.ButtonR2 -> Button.R2
            Key.ButtonX -> Button.X
            Key.ButtonY -> Button.Y
            Key.ButtonSelect -> Button.SELECT
            Key.ButtonStart -> Button.START
            else -> null
        }
    }
}

/** A small "L1" / "Y" key hint next to a control, like the button's face, so controller shortcuts are discoverable. */
@Composable
fun KeyHint(label: String, modifier: Modifier = Modifier) {
    val ink = MaterialTheme.colorScheme.onSurfaceVariant
    androidx.compose.foundation.layout.Box(
        modifier
            .height(20.dp)
            .widthIn(min = 26.dp)
            .background(ink.copy(alpha = 0.16f), RoundedCornerShape(6.dp))
            .border(1.dp, ink.copy(alpha = 0.4f), RoundedCornerShape(6.dp))
            .padding(horizontal = 5.dp),
        contentAlignment = androidx.compose.ui.Alignment.Center,
    ) {
        androidx.compose.material3.Text(
            label,
            color = ink,
            style = MaterialTheme.typography.labelSmall.copy(
                fontWeight = androidx.compose.ui.text.font.FontWeight.Bold,
                // Trim the font's built-in padding so the letters sit in the middle of the pill.
                platformStyle = androidx.compose.ui.text.PlatformTextStyle(includeFontPadding = false),
                lineHeightStyle = androidx.compose.ui.text.style.LineHeightStyle(
                    androidx.compose.ui.text.style.LineHeightStyle.Alignment.Center,
                    androidx.compose.ui.text.style.LineHeightStyle.Trim.Both,
                ),
            ),
        )
    }
}

/**
 * True while a gamepad is connected (the Retroid's built-in controls count), so controller hints don't clutter a
 * phone used by touch. Follows controllers being plugged in and out.
 */
@Composable
fun rememberHasGamepad(): Boolean {
    val ctx = androidx.compose.ui.platform.LocalContext.current
    val im = remember { ctx.getSystemService(android.content.Context.INPUT_SERVICE) as android.hardware.input.InputManager }
    fun check() = im.inputDeviceIds.any { id ->
        val d = im.getInputDevice(id) ?: return@any false
        !d.isVirtual && (d.sources and android.view.InputDevice.SOURCE_GAMEPAD) == android.view.InputDevice.SOURCE_GAMEPAD
    }
    var has by remember { mutableStateOf(check()) }
    androidx.compose.runtime.DisposableEffect(im) {
        val listener = object : android.hardware.input.InputManager.InputDeviceListener {
            override fun onInputDeviceAdded(id: Int) { has = check() }
            override fun onInputDeviceRemoved(id: Int) { has = check() }
            override fun onInputDeviceChanged(id: Int) { has = check() }
        }
        im.registerInputDeviceListener(listener, null)
        onDispose { im.unregisterInputDeviceListener(listener) }
    }
    return has
}

/** A console-style strip along the bottom naming what each button does here. Shown only with a gamepad connected. */
@Composable
fun HintBar(hints: List<Pair<String, String>>, modifier: Modifier = Modifier) {
    if (!rememberHasGamepad()) return
    androidx.compose.foundation.layout.Row(
        modifier
            .fillMaxWidth()
            .background(MaterialTheme.colorScheme.surface)
            .navigationBarsPadding()
            .height(34.dp)
            .padding(horizontal = 16.dp),
        verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
        horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(18.dp, androidx.compose.ui.Alignment.End),
    ) {
        hints.forEach { (key, label) ->
            androidx.compose.foundation.layout.Row(
                verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
                horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(6.dp),
            ) {
                KeyHint(key)
                androidx.compose.material3.Text(
                    label, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurface, maxLines = 1,
                )
            }
        }
    }
}
