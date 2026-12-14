// Decoder for Wwise Vorbis media (fmt 0xFFFF, 2017-era layout with a 0x2A-byte "vorb" block inside fmt).
// Packets are stored as [u16 size][payload] with no granule. Audio packets drop the packet-type bit and,
// for long blocks, the previous/next window flags: those come from the neighbouring packets' modes.
// The rest follows the Vorbis I specification (floor 1, residues 0/1/2, channel coupling, overlap-add).
using System;
using System.Collections.Generic;

namespace PortHub.AkPlayer
{
    public sealed class VorbisDecoder
    {
        readonly Wem w;
        readonly VorbisSetup s;
        public readonly int Channels, SampleRate, TotalSamples;
        readonly int bs0, bs1, firstPacket, dataEnd;
        readonly Mdct mdct0, mdct1;
        readonly float[] slope0, slope1;
        readonly PacketReader pr = new PacketReader();
        // per-decode scratch
        readonly float[][] spec, prev; readonly float[] time;
        readonly int[] floorY, finalY; readonly bool[] step2, noResidue, doNotDecode;
        readonly int[][] floorCurve; readonly int[][] classes;
        int packetPos, prevN; bool prevLong, havePrev;
        public int SamplesOut;

        static readonly float[] InvDb = MakeInvDb();
        static float[] MakeInvDb()
        {
            var t = new float[256];
            for (int i = 0; i < 256; i++) t[i] = (float)(1.0649863e-07 * Math.Exp(i * Math.Log(1 / 1.0649863e-07) / 255));
            return t;
        }

        public VorbisDecoder(Wem wem, List<byte[]> library)
        {
            w = wem; Channels = w.Channels; SampleRate = w.SampleRate;
            byte[] b = w.Buf; int vorb = w.FmtOffset + 0x18;
            if (w.FmtSize != 0x42) throw new NotSupportedException("Wwise Vorbis fmt size " + w.FmtSize);
            TotalSamples = BitConverter.ToInt32(b, vorb);
            int setupOff = BitConverter.ToInt32(b, vorb + 0x10), audioOff = BitConverter.ToInt32(b, vorb + 0x14);
            bs0 = 1 << b[vorb + 0x28]; bs1 = 1 << b[vorb + 0x29];
            int sp = w.DataOffset + setupOff;
            s = w.Setup ?? (w.Setup = VorbisSetup.Parse(b, sp + 2, BitConverter.ToUInt16(b, sp), Channels, library));
            firstPacket = w.DataOffset + audioOff; dataEnd = w.DataOffset + w.DataSize;
            mdct0 = Mdct.Shared(bs0); mdct1 = Mdct.Shared(bs1);
            slope0 = Slope(bs0 / 2); slope1 = Slope(bs1 / 2);
            spec = new float[Channels][]; prev = new float[Channels][]; floorCurve = new int[Channels][]; classes = new int[Channels][];
            for (int c = 0; c < Channels; c++) { spec[c] = new float[bs1 / 2]; prev[c] = new float[bs1]; floorCurve[c] = new int[bs1 / 2]; classes[c] = new int[bs1 / 2 + 64]; }
            time = new float[bs1];
            int maxX = 2; foreach (var f in s.Floors) maxX = Math.Max(maxX, f.X.Length);
            floorY = new int[maxX]; finalY = new int[maxX]; step2 = new bool[maxX];
            noResidue = new bool[Channels]; doNotDecode = new bool[Channels];
            Reset();
        }

        static readonly Dictionary<int, float[]> slopes = new Dictionary<int, float[]>();
        static float[] Slope(int len)
        {
            float[] t;
            lock (slopes) if (slopes.TryGetValue(len, out t)) return t;
            t = MakeSlope(len);
            lock (slopes) slopes[len] = t;
            return t;
        }
        static float[] MakeSlope(int len)
        {
            var t = new float[len];
            for (int i = 0; i < len; i++) { double x = Math.Sin((i + 0.5) / len * Math.PI / 2); t[i] = (float)Math.Sin(Math.PI / 2 * x * x); }
            return t;
        }

        public void Reset() { packetPos = firstPacket; havePrev = false; prevLong = false; SamplesOut = 0; }

        int ModeOf(int pkt)
        {
            if (pkt + 2 > dataEnd) return -1;
            int size = BitConverter.ToUInt16(w.Buf, pkt);
            if (size == 0 || pkt + 2 + size > dataEnd) return -1;
            pr.Reset(w.Buf, pkt + 2, size);
            int mode = (int)pr.Read(s.ModeBits);
            return mode < s.ModeBlockflag.Length ? mode : -1;
        }

        /// <summary>
        /// Decodes the next packet. Writes interleaved samples to dst at dstPos and returns how many sample frames
        /// were written (0 for the first packet), or -1 at the end of the stream. dst must hold bs1/2 frames.
        /// </summary>
        public int DecodePacket(float[] dst, int dstPos)
        {
            if (SamplesOut >= TotalSamples) return -1;
            int pkt = packetPos;
            if (pkt + 2 > dataEnd) return -1;
            int size = BitConverter.ToUInt16(w.Buf, pkt);
            if (pkt + 2 + size > dataEnd) return -1;
            packetPos = pkt + 2 + size;
            int nextMode = ModeOf(packetPos);
            bool nextLong = nextMode >= 0 && s.ModeBlockflag[nextMode];

            pr.Reset(w.Buf, pkt + 2, size);
            int mode = (int)pr.Read(s.ModeBits);
            if (mode >= s.ModeBlockflag.Length) return 0;
            bool isLong = s.ModeBlockflag[mode];
            int n = isLong ? bs1 : bs0, half = n / 2;
            var map = s.Mappings[s.ModeMapping[mode]];

            // floors
            for (int c = 0; c < Channels; c++)
            {
                var f = s.Floors[map.SubFloor[map.Mux[c]]];
                noResidue[c] = !DecodeFloor(f, floorCurve[c], half);
            }
            for (int k = 0; k < map.Magnitude.Length; k++)
                if (!noResidue[map.Magnitude[k]] || !noResidue[map.Angle[k]]) { noResidue[map.Magnitude[k]] = false; noResidue[map.Angle[k]] = false; }
            // residues per submap
            for (int c = 0; c < Channels; c++) Array.Clear(spec[c], 0, half);
            for (int sm = 0; sm < map.Submaps; sm++)
            {
                var chans = new List<int>();
                for (int c = 0; c < Channels; c++) if (map.Mux[c] == sm) chans.Add(c);
                DecodeResidue(s.Residues[map.SubResidue[sm]], chans, half);
            }
            // inverse coupling
            for (int k = map.Magnitude.Length - 1; k >= 0; k--)
            {
                float[] M = spec[map.Magnitude[k]], A = spec[map.Angle[k]];
                for (int j = 0; j < half; j++)
                {
                    float mv = M[j], av = A[j];
                    if (mv > 0) { if (av > 0) { A[j] = mv - av; } else { A[j] = mv; M[j] = mv + av; } }
                    else { if (av > 0) { A[j] = mv + av; } else { A[j] = mv; M[j] = mv - av; } }
                }
            }
            // floor curve, IMDCT, window, overlap-add
            int leftStart, leftLen, rightStart, rightLen;
            bool leftShort = isLong && !prevLong, rightShort = isLong && !nextLong;
            if (leftShort) { leftStart = n / 4 - bs0 / 4; leftLen = bs0 / 2; } else { leftStart = 0; leftLen = half; }
            if (rightShort) { rightStart = n * 3 / 4 - bs0 / 4; rightLen = bs0 / 2; } else { rightStart = half; rightLen = half; }
            float[] ls = leftLen == bs0 / 2 ? slope0 : slope1, rs = rightLen == bs0 / 2 ? slope0 : slope1;
            int frames = 0;
            for (int c = 0; c < Channels; c++)
            {
                var v = spec[c];
                if (noResidue[c]) Array.Clear(v, 0, half);
                else { var fc = floorCurve[c]; for (int j = 0; j < half; j++) v[j] *= InvDb[fc[j]]; }
                (isLong ? mdct1 : mdct0).Inverse(v, time);
                for (int i = 0; i < leftStart; i++) time[i] = 0;
                for (int i = 0; i < leftLen; i++) time[leftStart + i] *= ls[i];
                for (int i = 0; i < rightLen; i++) time[rightStart + i] *= rs[rightLen - 1 - i];
                for (int i = rightStart + rightLen; i < n; i++) time[i] = 0;

                if (havePrev)
                {
                    // output runs from the previous block's centre to this block's centre
                    int pc = prevN / 2, pRightStart = prevLong && !isLong ? prevN * 3 / 4 - bs0 / 4 : pc;
                    int o = 0;
                    var pv = prev[c];
                    for (int i = pc; i < pRightStart; i++, o++) dst[dstPos + o * Channels + c] = pv[i];
                    for (int i = 0; i < leftLen; i++, o++) dst[dstPos + o * Channels + c] = pv[pRightStart + i] + time[leftStart + i];
                    for (int i = leftStart + leftLen; i < half; i++, o++) dst[dstPos + o * Channels + c] = time[i];
                    frames = o;
                }
                Array.Copy(time, prev[c], n);
            }
            havePrev = true; prevN = n; prevLong = isLong;
            if (SamplesOut + frames > TotalSamples) frames = TotalSamples - SamplesOut;
            SamplesOut += frames;
            return frames;
        }

        bool DecodeFloor(Floor1 f, int[] curve, int n)
        {
            if (pr.ReadBit() == 0) return false;
            int range = f.Multiplier == 1 ? 256 : f.Multiplier == 2 ? 128 : f.Multiplier == 3 ? 86 : 64;
            int bits = BitReader.ILog((uint)(range - 1));
            floorY[0] = (int)pr.Read(bits); floorY[1] = (int)pr.Read(bits);
            int off = 2;
            for (int p = 0; p < f.PartClass.Length; p++)
            {
                int cls = f.PartClass[p], cdim = f.ClassDims[cls], cbits = f.ClassSubs[cls], csub = (1 << cbits) - 1, cval = 0;
                if (cbits > 0) { cval = s.Books[f.ClassMaster[cls]].Decode(pr); if (cval < 0) return false; }
                for (int j = 0; j < cdim; j++)
                {
                    int book = f.SubBooks[cls][cval & csub]; cval >>= cbits;
                    floorY[off + j] = book >= 0 ? Math.Max(0, s.Books[book].Decode(pr)) : 0;
                }
                off += cdim;
            }
            if (pr.Overrun) return false;
            int cnt = f.X.Length;
            finalY[0] = floorY[0]; finalY[1] = floorY[1]; step2[0] = step2[1] = true;
            for (int i = 2; i < cnt; i++)
            {
                int lo = f.Low[i], hi = f.High[i];
                int pred = RenderPoint(f.X[lo], finalY[lo], f.X[hi], finalY[hi], f.X[i]);
                int val = floorY[i], highroom = range - pred, lowroom = pred;
                int room = (highroom < lowroom ? highroom : lowroom) * 2;
                if (val != 0)
                {
                    step2[lo] = step2[hi] = step2[i] = true;
                    if (val >= room) finalY[i] = highroom > lowroom ? val - lowroom + pred : pred - val + highroom - 1;
                    else finalY[i] = (val & 1) != 0 ? pred - (val + 1) / 2 : pred + val / 2;
                }
                else { step2[i] = false; finalY[i] = pred; }
            }
            int lx = 0, ly = finalY[0] * f.Multiplier, hx = 0, hy = ly;
            for (int k = 1; k < cnt; k++)
            {
                int i = f.Sorted[k];
                if (!step2[i]) continue;
                hy = finalY[i] * f.Multiplier; hx = f.X[i];
                RenderLine(lx, ly, hx, hy, curve, n);
                lx = hx; ly = hy;
            }
            if (hx < n) RenderLine(hx, hy, n, hy, curve, n);
            return true;
        }

        static int RenderPoint(int x0, int y0, int x1, int y1, int x)
        {
            int dy = y1 - y0, adx = x1 - x0, ady = Math.Abs(dy);
            int off = ady * (x - x0) / adx;
            return dy < 0 ? y0 - off : y0 + off;
        }

        static void RenderLine(int x0, int y0, int x1, int y1, int[] v, int n)
        {
            int dy = y1 - y0, adx = x1 - x0, ady = Math.Abs(dy);
            if (adx <= 0) return;
            int bas = dy / adx, sy = dy < 0 ? bas - 1 : bas + 1, x = x0, y = y0, err = 0;
            ady -= Math.Abs(bas) * adx;
            if (x < n) v[x] = Clamp(y);
            for (x = x0 + 1; x < x1 && x < n; x++)
            {
                err += ady;
                if (err >= adx) { err -= adx; y += sy; } else y += bas;
                v[x] = Clamp(y);
            }
        }
        static int Clamp(int y) { return y < 0 ? 0 : y > 255 ? 255 : y; }

        float[] interleaved = new float[0];

        void DecodeResidue(Residue r, List<int> chans, int half)
        {
            int ch = chans.Count;
            bool any = false;
            for (int i = 0; i < ch; i++) { doNotDecode[i] = noResidue[chans[i]]; if (!doNotDecode[i]) any = true; }
            if (!any) return;
            float[][] vecs; int size, vch;
            if (r.Type == 2)
            {
                size = half * ch; vch = 1;
                if (interleaved.Length < size) interleaved = new float[size];
                Array.Clear(interleaved, 0, size);
                vecs = new[] { interleaved };
                doNotDecode[0] = false;
            }
            else
            {
                size = half; vch = ch; vecs = new float[ch][];
                for (int i = 0; i < ch; i++) vecs[i] = spec[chans[i]];
            }
            int begin = Math.Min(r.Begin, size), end = Math.Min(r.End, size);
            int parts = (end - begin) / r.PartSize;
            if (parts > 0)
            {
                var cbk = s.Books[r.ClassBook];
                int cw = cbk.Dims;
                for (int pass = 0; pass < 8; pass++)
                {
                    int pc = 0;
                    while (pc < parts)
                    {
                        if (pass == 0)
                            for (int j = 0; j < vch; j++)
                            {
                                if (doNotDecode[j]) continue;
                                int temp = cbk.Decode(pr);
                                if (temp < 0) goto done;
                                for (int i = cw - 1; i >= 0; i--) { classes[j][i + pc] = temp % r.Classifications; temp /= r.Classifications; }
                            }
                        for (int i = 0; i < cw && pc < parts; i++, pc++)
                            for (int j = 0; j < vch; j++)
                            {
                                if (doNotDecode[j]) continue;
                                int book = r.Books[classes[j][pc]][pass];
                                if (book < 0) continue;
                                var b = s.Books[book];
                                if (b.Vq == null) goto done;
                                int off = begin + pc * r.PartSize;
                                var v = vecs[j];
                                if (r.Type == 0)
                                {
                                    int step = r.PartSize / b.Dims;
                                    for (int k = 0; k < step; k++)
                                    {
                                        int e = b.Decode(pr); if (e < 0) goto done;
                                        for (int d = 0; d < b.Dims; d++) v[off + k + d * step] += b.Vq[e * b.Dims + d];
                                    }
                                }
                                else
                                {
                                    for (int k = 0; k < r.PartSize;)
                                    {
                                        int e = b.Decode(pr); if (e < 0) goto done;
                                        for (int d = 0; d < b.Dims && k < r.PartSize; d++, k++) v[off + k] += b.Vq[e * b.Dims + d];
                                    }
                                }
                            }
                    }
                }
            }
        done:
            if (r.Type == 2)
                for (int i = 0; i < ch; i++)
                {
                    var dv = spec[chans[i]];
                    for (int j = 0; j < half; j++) dv[j] = interleaved[j * ch + i];
                }
        }

        public float[] DecodeAll()
        {
            Reset();
            var outBuf = new float[(long)TotalSamples * Channels];
            var tmp = new float[bs1 / 2 * Channels];
            int pos = 0, got;
            while ((got = DecodePacket(tmp, 0)) >= 0)
            {
                Array.Copy(tmp, 0, outBuf, pos * Channels, got * Channels);
                pos += got;
            }
            if (pos < TotalSamples) Array.Resize(ref outBuf, pos * Channels);
            return outBuf;
        }
    }
}
