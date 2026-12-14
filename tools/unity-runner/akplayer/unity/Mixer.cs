// Plays the engine's mix through Unity's own audio output: a silent looping 2D AudioSource whose filter
// callback (audio thread) asks the engine for the next block.
using System;
using UnityEngine;

namespace PortHub.AkPlayer
{
    public sealed class Mixer : MonoBehaviour
    {
        public static volatile bool Paused;
        static System.IO.FileStream capture; static byte[] capBuf = new byte[0];

        /// <summary>Records the final mix as 16-bit stereo WAV (sizes left at 0 until StopCapture; readers can fix them up).</summary>
        public static void StartCapture(string path)
        {
            StopCapture();
            capture = new System.IO.FileStream(path, System.IO.FileMode.Create);
            int rate = AudioSettings.outputSampleRate > 0 ? AudioSettings.outputSampleRate : 48000;
            var h = new System.IO.BinaryWriter(capture);
            h.Write(0x46464952); h.Write(0); h.Write(0x45564157); h.Write(0x20746D66); h.Write(16);
            h.Write((short)1); h.Write((short)2); h.Write(rate); h.Write(rate * 4); h.Write((short)4); h.Write((short)16);
            h.Write(0x61746164); h.Write(0); h.Flush();
        }

        public static void StopCapture()
        {
            var c = capture; capture = null; if (c == null) return;
            long len = c.Length; c.Position = 4; c.Write(BitConverter.GetBytes((int)(len - 8)), 0, 4);
            c.Position = 40; c.Write(BitConverter.GetBytes((int)(len - 44)), 0, 4); c.Close();
        }

        static void Capture(float[] data, int channels)
        {
            var c = capture; if (c == null) return;
            int frames = data.Length / channels;
            if (capBuf.Length < frames * 4) capBuf = new byte[frames * 4];
            for (int i = 0; i < frames; i++)
                for (int ch = 0; ch < 2; ch++)
                {
                    float x = data[i * channels + Math.Min(ch, channels - 1)];
                    int s = (int)(Math.Max(-1f, Math.Min(1f, x)) * 32767);
                    capBuf[i * 4 + ch * 2] = (byte)s; capBuf[i * 4 + ch * 2 + 1] = (byte)(s >> 8);
                }
            try { c.Write(capBuf, 0, frames * 4); } catch { capture = null; }
        }
        static GameObject host;
        Engine engine;
        float[] buf = new float[0];
        bool failed;

        public static void Create(Engine e)
        {
            if (host != null) return;
            host = new GameObject("PortHub Audio");
            DontDestroyOnLoad(host);
            int rate = AudioSettings.outputSampleRate > 0 ? AudioSettings.outputSampleRate : 48000;
            var src = host.AddComponent<AudioSource>();
            src.clip = AudioClip.Create("porthub-silence", rate, 1, rate, false);
            src.loop = true; src.spatialBlend = 0; src.priority = 0; src.volume = 1; src.playOnAwake = false;
            src.bypassListenerEffects = true; src.bypassReverbZones = true;
            var m = host.AddComponent<Mixer>();
            m.engine = e;
            src.Play();
        }

        public static void Destroy() { if (host != null) UnityEngine.Object.Destroy(host); host = null; }

        // Stall watch: a game frame or a mix block that takes over 250 ms is logged, with the garbage collections
        // in between and the slowest mix block, to tell sound-side stalls from the game's own.
        static readonly System.Diagnostics.Stopwatch clock = System.Diagnostics.Stopwatch.StartNew();
        long lastFrame = -1; int lastGc; static volatile int slowestMix; int stalls;
        void Update()
        {
            long now = clock.ElapsedMilliseconds; int gc = GC.CollectionCount(0);
            if (lastFrame >= 0 && now - lastFrame > 250 && stalls < 200)
            {
                stalls++;
                Debug.Log("PortHub audio: frame took " + (now - lastFrame) + " ms, " + (gc - lastGc) + " GCs, slowest mix " + slowestMix + " ms, heap " + (GC.GetTotalMemory(false) >> 20) + " MB");
            }
            if (lastFrame < 0 || now - lastFrame > 250) slowestMix = 0;
            lastFrame = now; lastGc = gc;
        }

        void OnAudioFilterRead(float[] data, int channels)
        {
            long t0 = clock.ElapsedMilliseconds;
            try { Mix(data, channels); }
            finally { int d = (int)(clock.ElapsedMilliseconds - t0); if (d > slowestMix) slowestMix = d; if (d > 250) Debug.Log("PortHub audio: mix block took " + d + " ms"); }
        }

        void Mix(float[] data, int channels)
        {
            var e = engine;
            if (e == null || failed || Paused) { Array.Clear(data, 0, data.Length); return; }
            int frames = data.Length / channels;
            if (buf.Length < frames * 2) buf = new float[frames * 2];
            try { e.Render(buf, frames); }
            catch (Exception ex) { failed = true; Debug.LogError("PortHub audio: render failed: " + ex); return; }
            if (channels == 2) { Array.Copy(buf, data, frames * 2); Capture(data, channels); return; }
            for (int i = 0; i < frames; i++)
            {
                if (channels == 1) { data[i] = 0.5f * (buf[i * 2] + buf[i * 2 + 1]); continue; }
                int o = i * channels;
                data[o] = buf[i * 2]; data[o + 1] = buf[i * 2 + 1];
                for (int c = 2; c < channels; c++) data[o + c] = 0;
            }
            Capture(data, channels);
        }
    }
}
