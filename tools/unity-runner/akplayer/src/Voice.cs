// One playing sound: streams its source, resamples (linear) with pitch, applies gain, low-pass and fades.
using System;

namespace PortHub.AkPlayer
{
    public sealed class Voice
    {
        public readonly PcmSource Src; public readonly Node Node; public readonly Instance Inst;
        public Action OnDone; public long StartAt; public int LoopsLeft; public bool Paused, Finished;
        public long SourceEnd = -1;            // stop when the source reaches this frame (music clip end trim)
        public float ExtraDb;                  // music fades/automation offset
        public uint HdrBus; public float HdrLevel;  // HDR bus this voice feeds and its loudness arriving there (dB)
        readonly int C;
        float[] sbuf = new float[0]; int sLen; double sp; bool srcEnd; int srcPos;
        float volRand, pitchRand;
        float fade = 1, fadeStep, fadeTarget = 1; bool stopping;
        float gainL = -1, gainR, ratio = 1, lpfA, hpfA; float[] z, hz, hx;
        int tick;

        public Voice(PcmSource src, Node node, Instance inst, Engine e)
        {
            Src = src; Node = node; Inst = inst; C = src.Channels; z = new float[C]; hz = new float[C]; hx = new float[C];
        }

        public string Describe(Engine e)
        {
            float vol, pitch, lpf; e.Params(Node.Id, Inst.Go, out vol, out pitch, out lpf);
            return Node.Id + (StartAt > e.Now ? " (starts in " + (StartAt - e.Now) * 1000 / e.Rate + "ms)" : "") + " vol " + (vol + volRand + ExtraDb).ToString("F1") + "dB fade " + fade.ToString("F2") + (stopping ? " stopping" : "") + " pos " + srcPos;
        }

        public void SeekSource(int frame) { Src.Seek(frame); srcPos = frame; sLen = 0; sp = 0; srcEnd = false; }

        public void RandomizeFrom(Engine e, Random r)
        {
            for (uint id = Node.Id, guard = 0; id != 0 && guard < 32; guard++)
            {
                var n = e.Get<Node>(id); if (n == null) break;
                float lo, hi;
                if (n.Props.Range(PropId.Volume, out lo, out hi)) volRand += lo + (float)r.NextDouble() * (hi - lo);
                if (n.Props.Range(PropId.Pitch, out lo, out hi)) pitchRand += lo + (float)r.NextDouble() * (hi - lo);
                id = n.ParentId;
            }
        }

        public void FadeIn(int frames) { if (frames <= 0) return; fade = 0; fadeTarget = 1; fadeStep = 1f / frames; }

        public void Stop(int fadeFrames)
        {
            if (fadeFrames <= 0 || gainL < 0) { Finished = true; return; }
            stopping = true; fadeTarget = 0; fadeStep = Math.Max(fade / fadeFrames, 1e-6f);
        }

        /// <summary>Fade to a level over frames without stopping (music crossfades use Stop instead).</summary>
        public void FadeTo(float level, int frames) { fadeTarget = level; fadeStep = frames <= 0 ? 1 : Math.Abs(level - fade) / frames; }

        void UpdateParams(Engine e, out float newL, out float newR)
        {
            float vol, pitch, lpf, pre, hpf; uint hb;
            e.Params(Node.Id, Inst.Go, out vol, out pitch, out lpf, out hb, out pre, out hpf);
            var sp3 = e.SpatialFor(Node.Id, Inst.Go);
            float own = volRand + ExtraDb + sp3.VolDb;
            HdrBus = hb;
            if (hb != 0) { HdrLevel = pre + own + (fade > 0.001f ? 20f * (float)Math.Log10(fade) : -60f) + Src.HdrAt(srcPos); vol += e.HdrGain(hb); }
            vol += own; pitch += pitchRand; lpf += sp3.Lpf;
            float g = vol <= -96f ? 0f : (float)Math.Pow(10, vol / 20.0);
            if (!sp3.Is3D) { if (C == 1) { newL = newR = g * 0.70710678f; } else { newL = newR = g; } }
            else
            {
                // constant-power pan; centre gives -3 dB per side, like the 2D mono case
                double th = (sp3.Pan + 1) * Math.PI / 4;
                float pl = (float)Math.Cos(th), pr = (float)Math.Sin(th);
                if (C == 1) { newL = g * pl; newR = g * pr; }
                else { newL = g * Math.Min(1f, pl * 1.41421356f); newR = g * Math.Min(1f, pr * 1.41421356f); }
            }
            ratio = (float)(Src.Rate / (double)e.Rate * Math.Pow(2, pitch / 1200.0));
            lpf = Math.Max(0, Math.Min(100, lpf));
            if (lpf <= 0.5f) lpfA = 0;
            else { double f = 20000 * Math.Pow(2, -lpf / 10.0); lpfA = (float)Math.Exp(-2 * Math.PI * f / e.Rate); }
            // high-pass: the low-pass scale mirrored (10 -> ~40 Hz, 50 -> ~625 Hz), one pole
            hpf = Math.Max(0, Math.Min(100, hpf));
            if (hpf <= 0.5f) hpfA = 0;
            else { double f = 20000 * Math.Pow(2, -(100 - hpf) / 10.0); hpfA = (float)Math.Exp(-2 * Math.PI * f / e.Rate); }
        }

        bool Refill(int ip)
        {
            // keep frames from ip on, read more after them
            int keep = Math.Max(0, sLen - ip);
            int want = 1024;
            if (sbuf.Length < (keep + want) * C) Array.Resize(ref sbuf, (keep + want) * C);
            if (keep > 0 && ip > 0) Array.Copy(sbuf, ip * C, sbuf, 0, keep * C);
            sp -= ip; sLen = keep;
            int got = 0, emptyLoops = 0;
            while (got < want && !srcEnd)
            {
                if (emptyLoops > 2) { srcEnd = true; break; }  // a loop that yields nothing would spin forever
                int limit = LoopsLeft != 0 ? Src.LoopEnd : (SourceEnd >= 0 ? (int)Math.Min(SourceEnd, Src.Length) : Src.Length);
                if (limit <= 0) limit = int.MaxValue;
                int toRead = Math.Min(want - got, limit - srcPos);
                int n = toRead > 0 ? Src.Read(sbuf, (sLen + got) * C, toRead) : 0;
                got += n; srcPos += n;
                if (n < toRead || srcPos >= limit)
                {
                    if (LoopsLeft != 0 && Src.LoopEnd > Src.LoopStart)
                    {
                        if (LoopsLeft > 0) LoopsLeft--;
                        Src.Seek(Src.LoopStart); srcPos = Src.LoopStart;
                        if (n == 0) emptyLoops++; else emptyLoops = 0;
                    }
                    else srcEnd = true;
                }
            }
            sLen += got;
            return got > 0;
        }

        public void Mix(Engine e, float[] outBuf, int off, int n)
        {
            if (Finished || Paused) return;
            int skip = 0;
            if (StartAt > e.Now) { if (StartAt >= e.Now + n) return; skip = (int)(StartAt - e.Now); }
            float newL, newR;
            if (gainL < 0 || (tick++ & 3) == 0) { UpdateParams(e, out newL, out newR); if (gainL < 0) { gainL = newL; gainR = newR; } }
            else { newL = gainL; newR = gainR; }
            int count = n - skip;
            float dL = (newL - gainL) / count, dR = (newR - gainR) / count;
            for (int i = skip; i < n; i++)
            {
                int ip = (int)sp;
                if (ip + 1 >= sLen)
                {
                    if (!srcEnd) Refill(ip);
                    ip = (int)sp;
                    if (ip + 1 >= sLen) { Finished = true; break; }
                }
                float t = (float)(sp - ip);
                float l, r;
                int a = ip * C, b = a + C;
                if (C == 1)
                {
                    float s = sbuf[a] + (sbuf[b] - sbuf[a]) * t;
                    if (lpfA > 0) { z[0] += (1 - lpfA) * (s - z[0]); s = z[0]; }
                    if (hpfA > 0) { float y = hpfA * (hz[0] + s - hx[0]); hx[0] = s; hz[0] = y; s = y; }
                    l = r = s;
                }
                else
                {
                    l = sbuf[a] + (sbuf[b] - sbuf[a]) * t;
                    r = sbuf[a + 1] + (sbuf[b + 1] - sbuf[a + 1]) * t;
                    if (lpfA > 0) { z[0] += (1 - lpfA) * (l - z[0]); l = z[0]; z[1] += (1 - lpfA) * (r - z[1]); r = z[1]; }
                    if (hpfA > 0)
                    {
                        float yl = hpfA * (hz[0] + l - hx[0]); hx[0] = l; hz[0] = yl; l = yl;
                        float yr = hpfA * (hz[1] + r - hx[1]); hx[1] = r; hz[1] = yr; r = yr;
                    }
                }
                gainL += dL; gainR += dR;
                outBuf[(off + i) * 2] += l * gainL * fade;
                outBuf[(off + i) * 2 + 1] += r * gainR * fade;
                sp += ratio;
                if (fade != fadeTarget)
                {
                    if (fade < fadeTarget) { fade += fadeStep; if (fade > fadeTarget) fade = fadeTarget; }
                    else { fade -= fadeStep; if (fade < fadeTarget) fade = fadeTarget; }
                }
                if (stopping && fade <= 0) { Finished = true; break; }
            }
            gainL = newL; gainR = newR;
        }
    }
}
