// Wwise encoded media (.wem): a RIFF/WAVE file whose fmt chunk names the codec.
using System;

namespace PortHub.AkPlayer
{
    public enum WemCodec { Unknown, ImaAdpcm, Vorbis, Pcm }

    public sealed class Wem
    {
        public WemCodec Codec;
        public int Channels, SampleRate, BlockAlign;
        public byte[] Buf;
        public int FmtOffset, FmtSize;     // fmt chunk body
        public int DataOffset, DataSize;   // data chunk body
        public int LoopStart = -1, LoopEnd = -1;  // in samples, from the smpl chunk
        public VorbisSetup Setup;   // parsed once, shared by every decoder of this sound
        public int[] HdrPos; public float[] HdrDb;  // HDR loudness envelope from the akd chunk: sample position, dB

        public static Wem Parse(byte[] buf, int off, int size)
        {
            if (BitConverter.ToUInt32(buf, off) != 0x46464952) throw new FormatException("not RIFF"); // RIFF
            var w = new Wem { Buf = buf };
            int end = off + size, i = off + 12;
            while (i + 8 <= end)
            {
                uint tag = BitConverter.ToUInt32(buf, i);
                int sz = BitConverter.ToInt32(buf, i + 4);
                int body = i + 8;
                if (tag == 0x20746D66) // "fmt "
                {
                    ushort fmt = BitConverter.ToUInt16(buf, body);
                    w.Channels = BitConverter.ToUInt16(buf, body + 2);
                    w.SampleRate = BitConverter.ToInt32(buf, body + 4);
                    w.BlockAlign = BitConverter.ToUInt16(buf, body + 12);
                    w.FmtOffset = body; w.FmtSize = sz;
                    w.Codec = fmt == 2 ? WemCodec.ImaAdpcm : fmt == 0xFFFF ? WemCodec.Vorbis : fmt == 1 || fmt == 0xFFFE ? WemCodec.Pcm : WemCodec.Unknown;
                }
                else if (tag == 0x6C706D73 && sz >= 0x2C) // "smpl": first loop
                {
                    if (BitConverter.ToInt32(buf, body + 0x1C) > 0)
                    {
                        w.LoopStart = BitConverter.ToInt32(buf, body + 0x2C);
                        w.LoopEnd = BitConverter.ToInt32(buf, body + 0x30) + 1;
                    }
                }
                else if (tag == 0x20646B61 && sz >= 16) // "akd ": HDR envelope (count at +8, then 6-byte points: u32 position, u16 dB below full scale)
                {
                    int n = BitConverter.ToInt32(buf, body + 8);
                    if (n > 0 && 16 + n * 6 <= sz)
                    {
                        w.HdrPos = new int[n]; w.HdrDb = new float[n];
                        for (int k = 0; k < n; k++) { w.HdrPos[k] = BitConverter.ToInt32(buf, body + 16 + k * 6); w.HdrDb[k] = -BitConverter.ToUInt16(buf, body + 20 + k * 6); }
                    }
                }
                else if (tag == 0x61746164) // "data"
                {
                    w.DataOffset = body; w.DataSize = Math.Min(sz, end - body);
                }
                i = body + sz + (sz & 1);
            }
            return w;
        }
    }
}
