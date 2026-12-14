// Fast LSB-first reader for one Vorbis audio packet. Reads past the end return zeros and set Overrun,
// which the decoder treats as the packet ending early (allowed by the Vorbis spec).
namespace PortHub.AkPlayer
{
    public sealed class PacketReader
    {
        byte[] d; int bit, endBit;
        public bool Overrun;

        public void Reset(byte[] data, int offset, int length) { d = data; bit = offset * 8; endBit = (offset + length) * 8; Overrun = false; }

        public uint Peek(int n)
        {
            int byteIx = bit >> 3, sh = bit & 7;
            ulong acc = 0;
            int endByte = endBit >> 3;
            for (int i = 0; i < 5; i++) { int b = byteIx + i; if (b < endByte) acc |= (ulong)d[b] << (8 * i); }
            return (uint)((acc >> sh) & ((1UL << n) - 1));
        }

        public void Skip(int n) { bit += n; if (bit > endBit) Overrun = true; }

        public uint Read(int n)
        {
            if (n == 0) return 0;
            if (n <= 24) { uint v = Peek(n); Skip(n); return v; }
            uint lo = Peek(16); Skip(16); uint hi = Peek(n - 16); Skip(n - 16);
            return lo | hi << 16;
        }

        public int ReadBit() { int v = (int)Peek(1); Skip(1); return v; }
    }
}
