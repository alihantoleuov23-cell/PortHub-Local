// Inverse MDCT as Vorbis defines it: y[n] = sum_k X[k] cos(2pi/N (n + 1/2 + N/4)(k + 1/2)), N = 2M outputs.
// Computed through a DCT-IV of size M, which uses a complex FFT of size M/2:
//   c[p] = X[2p] + i X[M-1-2p];  v[p] = c[p] e^{-i pi p / M};  V = FFT(v);  Y[q] = V[q] e^{-i pi (q + 1/4) / M}
//   w[2q] = Re Y[q],  w[M-1-2q] = -Im Y[q]
// then y[n] = W(n + M/2) with W(m) = w[m] (m < M), -w[2M-1-m] (m < 2M), -w[m-2M] (otherwise).
using System;

namespace PortHub.AkPlayer
{
    public sealed class Mdct
    {
        readonly int n, m, h;
        readonly float[] preC, preS, postC, postS, fftC, fftS, w, re, im;
        readonly int[] rev;

        // Tables depend only on the block size; the scratch buffers make one instance usable by one thread at a time,
        // so decoders share one per size and thread.
        [ThreadStatic] static System.Collections.Generic.Dictionary<int, Mdct> perThread;
        public static Mdct Shared(int blocksize)
        {
            if (perThread == null) perThread = new System.Collections.Generic.Dictionary<int, Mdct>();
            Mdct m;
            if (!perThread.TryGetValue(blocksize, out m)) perThread[blocksize] = m = new Mdct(blocksize);
            return m;
        }

        public Mdct(int blocksize)
        {
            n = blocksize; m = n / 2; h = m / 2;
            preC = new float[h]; preS = new float[h]; postC = new float[h]; postS = new float[h];
            for (int p = 0; p < h; p++)
            {
                preC[p] = (float)Math.Cos(Math.PI * p / m); preS[p] = (float)-Math.Sin(Math.PI * p / m);
                postC[p] = (float)Math.Cos(Math.PI * (p + 0.25) / m); postS[p] = (float)-Math.Sin(Math.PI * (p + 0.25) / m);
            }
            fftC = new float[h / 2 + 1]; fftS = new float[h / 2 + 1];
            for (int k = 0; k <= h / 2; k++) { fftC[k] = (float)Math.Cos(2 * Math.PI * k / h); fftS[k] = (float)-Math.Sin(2 * Math.PI * k / h); }
            int bits = BitReader.ILog((uint)h) - 1;
            rev = new int[h];
            for (int i = 0; i < h; i++) { int r = 0; for (int b = 0; b < bits; b++) r |= (i >> b & 1) << (bits - 1 - b); rev[i] = r; }
            w = new float[m]; re = new float[h]; im = new float[h];
        }

        /// <summary>x: M spectral coefficients; y: receives N time samples.</summary>
        public void Inverse(float[] x, float[] y)
        {
            for (int p = 0; p < h; p++)
            {
                float a = x[2 * p], b = x[m - 1 - 2 * p];
                int r = rev[p];
                re[r] = a * preC[p] - b * preS[p];
                im[r] = a * preS[p] + b * preC[p];
            }
            for (int size = 2; size <= h; size <<= 1)
            {
                int half = size >> 1, step = h / size;
                for (int start = 0; start < h; start += size)
                    for (int k = 0; k < half; k++)
                    {
                        float c = fftC[k * step], s = fftS[k * step];
                        int i0 = start + k, i1 = i0 + half;
                        float tr = re[i1] * c - im[i1] * s, ti = re[i1] * s + im[i1] * c;
                        re[i1] = re[i0] - tr; im[i1] = im[i0] - ti;
                        re[i0] += tr; im[i0] += ti;
                    }
            }
            for (int q = 0; q < h; q++)
            {
                float yr = re[q] * postC[q] - im[q] * postS[q];
                float yi = re[q] * postS[q] + im[q] * postC[q];
                w[2 * q] = yr; w[m - 1 - 2 * q] = -yi;
            }
            int hm = m / 2;
            for (int i = 0; i < n; i++)
            {
                int k = i + hm;
                y[i] = k < m ? w[k] : k < 2 * m ? -w[2 * m - 1 - k] : -w[k - 2 * m];
            }
        }

        public static void Naive(float[] x, float[] y, int n)
        {
            for (int i = 0; i < n; i++)
            {
                double s = 0;
                for (int k = 0; k < n / 2; k++) s += x[k] * Math.Cos(2 * Math.PI / n * (i + 0.5 + n / 4.0) * (k + 0.5));
                y[i] = (float)s;
            }
        }
    }
}
