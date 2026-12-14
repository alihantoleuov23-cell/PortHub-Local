// PortHub's stand-in for J2i.Net.XInputWrapper (Windows XInput through xinput9_1_0.dll), for Unity 5 games such as
// Ori and the Blind Forest that read the controller only through it. It has the same assembly name, namespace and
// members the game calls, and answers them from the Android player's own joystick input: Unity's joystick buttons
// (Android order: A, B, X, Y, L1, R1, L2, R2, L3, R3, Start, Select) and the game's "Joystick0AxisN" input axes
// (Android order: X, Y, Z, RZ, hat X, hat Y, left trigger, right trigger). Vibration is ignored.
using System;
using UnityEngine;

[assembly: System.Reflection.AssemblyVersion("1.0.0.0")]
namespace J2i.Net.XInputWrapper
{
    public class XboxController
    {
        public const int MAX_CONTROLLER_COUNT = 4;
        public const int FIRST_CONTROLLER_INDEX = 0;
        public const int LAST_CONTROLLER_INDEX = MAX_CONTROLLER_COUNT - 1;
        static readonly XboxController[] Controllers =
            { new XboxController(0), new XboxController(1), new XboxController(2), new XboxController(3) };
        readonly int index;

        XboxController(int playerIndex) { index = playerIndex; }

        public static XboxController RetrieveController(int index)
        {
            return Controllers[index < 0 || index > LAST_CONTROLLER_INDEX ? 0 : index];
        }

        public static void StartPolling() { }
        public static void StopPolling() { }

        // Only the first controller: the Android player numbers its joysticks from 1, and "Joystick0" axes read
        // all of them, which is what a handheld with one built-in pad wants.
        public bool IsConnected
        {
            get { return index == 0 && Present(); }
            set { }
        }

        static int checkedFrame = -1;
        static bool present;
        static bool Present()
        {
            if (checkedFrame == Time.frameCount) return present;
            checkedFrame = Time.frameCount;
            var names = Input.GetJoystickNames();
            present = false;
            if (names != null) foreach (var n in names) if (!string.IsNullOrEmpty(n)) present = true;
            return present;
        }

        static bool Button(int n) { return Input.GetKey(KeyCode.JoystickButton0 + n); }
        static float Axis(int n) { return Input.GetAxisRaw(AxisNames[n]); }
        static readonly string[] AxisNames =
        {
            null, "Joystick0Axis1", "Joystick0Axis2", "Joystick0Axis3", "Joystick0Axis4", "Joystick0Axis5",
            "Joystick0Axis6", "Joystick0Axis7", "Joystick0Axis8", "Joystick0Axis9", "Joystick0Axis10"
        };

        public bool IsAPressed { get { return Button(0); } }
        public bool IsBPressed { get { return Button(1); } }
        public bool IsXPressed { get { return Button(2); } }
        public bool IsYPressed { get { return Button(3); } }
        public bool IsLeftShoulderPressed { get { return Button(4); } }
        public bool IsRightShoulderPressed { get { return Button(5); } }
        public bool IsLeftStickPressed { get { return Button(8); } }
        public bool IsRightStickPressed { get { return Button(9); } }
        public bool IsStartPressed { get { return Button(10); } }
        public bool IsBackPressed { get { return Button(11); } }

        // The d-pad arrives as hat axes (5, 6; down is positive) on most Android pads, as buttons on some.
        public bool IsDPadUpPressed { get { return Axis(6) < -0.5f; } }
        public bool IsDPadDownPressed { get { return Axis(6) > 0.5f; } }
        public bool IsDPadLeftPressed { get { return Axis(5) < -0.5f; } }
        public bool IsDPadRightPressed { get { return Axis(5) > 0.5f; } }

        // XInput ranges: triggers 0..255, sticks -32768..32767 with up positive. "Joystick0Axis2" is already
        // inverted by the game's input settings; the right stick's Y (axis 4) is not.
        public int LeftTrigger { get { return Trigger(Axis(7), Button(6)); } }
        public int RightTrigger { get { return Trigger(Axis(8), Button(7)); } }
        public int LeftThumbStickX { get { return Stick(Axis(1)); } }
        public int LeftThumbStickY { get { return Stick(Axis(2)); } }
        public int RightThumbStickX { get { return Stick(Axis(3)); } }
        public int RightThumbStickY { get { return Stick(-Axis(4)); } }

        static int Trigger(float v, bool pressed) { return pressed ? 255 : (int)(Math.Max(0f, Math.Min(1f, v)) * 255); }
        static int Stick(float v) { return (int)(Math.Max(-1f, Math.Min(1f, v)) * 32767); }

        public void Vibrate(double leftMotor, double rightMotor) { }
        public void Vibrate(double leftMotor, double rightMotor, TimeSpan length) { }

        public override string ToString() { return "PortHub controller " + index; }
    }
}
