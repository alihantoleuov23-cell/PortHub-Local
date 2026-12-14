// LSB-first bit reader, the bit order Vorbis (and Wwise's packed Vorbis) uses.
namespace PortHub.AkPlayer
{
    public sealed class BitReader
    {
        readonly byte[] d; readonly int end;
        public long Bit;  // absolute bit position
        public bool Overrun;

        public BitReader(byte[] data, int offset, int length) { d = data; Bit = (long)offset * 8; end = offset + length; }

        public uint Read(int n)
        {
            uint v = 0;
            for (int i = 0; i < n; i++)
            {
                int byteIx = (int)(Bit >> 3);
                if (byteIx >= end) { Overrun = true; return 0; }
                v |= (uint)((d[byteIx] >> (int)(Bit & 7)) & 1) << i;
                Bit++;
            }
            return v;
        }

        public bool Flag() { return Read(1) != 0; }
        public int BytePos { get { return (int)((Bit + 7) >> 3); } }
        public int BitsLeft { get { return (int)((long)end * 8 - Bit); } }

        public static int ILog(uint v) { int r = 0; while (v != 0) { r++; v >>= 1; } return r; }
    }
}
