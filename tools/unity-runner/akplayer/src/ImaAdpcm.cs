// Wwise's IMA ADPCM (fmt 0x0002): blocks of 36 bytes per channel, channel blocks back to back.
// Each channel block: int16 first sample, uint8 step index, 1 pad byte, 32 bytes of nibbles (low nibble first).
// A block yields 64 samples: the header sample plus 63 decoded nibbles (the last nibble is unused).
namespace PortHub.AkPlayer
{
    public static class ImaAdpcm
    {
        public const int BlockBytes = 36, BlockSamples = 64;

        static readonly int[] StepTable = {
            7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
            118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
            1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
            6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
        static readonly int[] IndexTable = { -1, -1, -1, -1, 2, 4, 6, 8 };

        public static int SampleCount(Wem w) { return w.DataSize / (BlockBytes * w.Channels) * BlockSamples; }

        /// <summary>Decodes one block (all channels) into interleaved floats at out[outPos..].</summary>
        public static void DecodeBlock(byte[] src, int blockOff, int channels, float[] dst, int dstPos)
        {
            for (int c = 0; c < channels; c++)
            {
                int p = blockOff + c * BlockBytes;
                int pred = (short)(src[p] | src[p + 1] << 8);
                int index = src[p + 2]; if (index > 88) index = 88;
                int o = dstPos + c;
                dst[o] = pred / 32768f; o += channels;
                for (int n = 0; n < BlockSamples - 1; n++)
                {
                    int b = src[p + 4 + (n >> 1)];
                    int nib = (n & 1) == 0 ? b & 0xF : b >> 4;
                    int step = StepTable[index];
                    int diff = step >> 3;
                    if ((nib & 1) != 0) diff += step >> 2;
                    if ((nib & 2) != 0) diff += step >> 1;
                    if ((nib & 4) != 0) diff += step;
                    if ((nib & 8) != 0) diff = -diff;
                    pred += diff;
                    if (pred > 32767) pred = 32767; else if (pred < -32768) pred = -32768;
                    index += IndexTable[nib & 7];
                    if (index < 0) index = 0; else if (index > 88) index = 88;
                    dst[o] = pred / 32768f; o += channels;
                }
            }
        }

        public static float[] DecodeAll(Wem w)
        {
            int blocks = w.DataSize / (BlockBytes * w.Channels);
            var pcm = new float[blocks * BlockSamples * w.Channels];
            for (int k = 0; k < blocks; k++)
                DecodeBlock(w.Buf, w.DataOffset + k * BlockBytes * w.Channels, w.Channels, pcm, k * BlockSamples * w.Channels);
            return pcm;
        }
    }
}
