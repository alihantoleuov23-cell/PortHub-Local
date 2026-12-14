// Vorbis decoding structures, filled from Wwise's compact setup packet.
// Wwise's setup is a standard Vorbis setup header with fixed fields left out: codebooks are numbers into the
// codebook library (see Codebooks.cs), floor/residue/mapping types and mode window/transform fields are shortened
// or dropped, and there is no time-domain section.
using System;
using System.Collections.Generic;

namespace PortHub.AkPlayer
{
    public sealed class Codebook
    {
        public int Dims, Entries;
        public byte[] Lengths;     // 0 = entry unused
        public float[] Vq;         // Entries * Dims, or null for scalar-only books
        const int LutBits = 10;
        int[] lut;                 // peeked bits -> (entry << 5 | length), or -1 for longer codes
        int[] tree;                // pairs of children: >0 node index, <0 ~entry, 0 none
        int single = -1;

        // Codebooks never change once built: one per library entry, shared by every decoder.
        static readonly Dictionary<byte[], Codebook> shared = new Dictionary<byte[], Codebook>();
        public static Codebook Shared(byte[] packed)
        {
            Codebook cb;
            lock (shared) if (shared.TryGetValue(packed, out cb)) return cb;
            cb = FromCompact(packed);
            lock (shared) shared[packed] = cb;
            return cb;
        }

        public static Codebook FromCompact(byte[] packed)
        {
            var br = new BitReader(packed, 0, packed.Length);
            var cb = new Codebook { Dims = (int)br.Read(4), Entries = (int)br.Read(14) };
            cb.Lengths = new byte[cb.Entries];
            if (br.Flag())
            {
                int cur = 0, len = (int)br.Read(5) + 1;
                while (cur < cb.Entries)
                {
                    int num = (int)br.Read(BitReader.ILog((uint)(cb.Entries - cur)));
                    for (int i = 0; i < num && cur < cb.Entries; i++) cb.Lengths[cur++] = (byte)len;
                    len++;
                }
            }
            else
            {
                int lb = (int)br.Read(3);
                bool sparse = br.Flag();
                for (int i = 0; i < cb.Entries; i++)
                    if (!sparse || br.Flag()) cb.Lengths[i] = (byte)(br.Read(lb) + 1);
            }
            if (br.Flag())
            {
                float min = Unpack(br.Read(32)), delta = Unpack(br.Read(32));
                int vb = (int)br.Read(4) + 1; bool seq = br.Flag();
                int q = Codebooks.Quantvals(cb.Entries, cb.Dims);
                var mult = new uint[q];
                for (int i = 0; i < q; i++) mult[i] = br.Read(vb);
                cb.Vq = new float[cb.Entries * cb.Dims];
                for (int e = 0; e < cb.Entries; e++)
                {
                    float last = 0; int div = 1;
                    for (int j = 0; j < cb.Dims; j++)
                    {
                        float v = mult[(e / div) % q] * delta + min + last;
                        if (seq) last = v;
                        cb.Vq[e * cb.Dims + j] = v;
                        div *= q;
                    }
                }
            }
            cb.Build();
            return cb;
        }

        static float Unpack(uint x)
        {
            double mant = x & 0x1FFFFF; int exp = (int)((x & 0x7FE00000) >> 21);
            if ((x & 0x80000000) != 0) mant = -mant;
            return (float)(mant * Math.Pow(2, exp - 788));
        }

        void Build()
        {
            int used = 0, last = -1;
            for (int i = 0; i < Entries; i++) if (Lengths[i] > 0) { used++; last = i; }
            if (used == 1) { single = last; return; }
            var nodes = new List<int> { 0, 0 };
            lut = new int[1 << LutBits];
            for (int i = 0; i < lut.Length; i++) lut[i] = -1;
            for (int i = 0; i < Entries; i++)
            {
                int len = Lengths[i];
                if (len == 0) continue;
                uint code = CodeFor(i);
                // tree insert, MSB of the codeword first
                int node = 0;
                for (int b = len - 1; b >= 0; b--)
                {
                    int bit = (int)(code >> b) & 1;
                    int slot = node * 2 + bit;
                    if (b == 0) { nodes[slot] = ~i; break; }
                    if (nodes[slot] <= 0) { nodes[slot] = nodes.Count / 2; nodes.Add(0); nodes.Add(0); }
                    node = nodes[slot];
                }
                if (len <= LutBits)
                {
                    uint rev = 0;
                    for (int b = 0; b < len; b++) rev |= ((code >> b) & 1) << (len - 1 - b);
                    for (uint hi = 0; hi < (1u << (LutBits - len)); hi++) lut[rev | hi << len] = i << 5 | len;
                }
            }
            tree = nodes.ToArray();
        }

        // Codewords are assigned in entry order by the Vorbis "lowest available" rule; computed once in Build.
        uint[] codes;
        uint CodeFor(int i)
        {
            if (codes == null)
            {
                codes = new uint[Entries];
                var m = new uint[33];
                for (int k = 0; k < Entries; k++)
                {
                    int len = Lengths[k];
                    if (len == 0) continue;
                    uint entry = m[len];
                    codes[k] = entry;
                    for (int j = len; j > 0; j--)
                    {
                        if ((m[j] & 1) != 0) { if (j == 1) m[1]++; else m[j] = m[j - 1] << 1; break; }
                        m[j]++;
                    }
                    for (int j = len + 1; j < 33; j++)
                        if ((m[j] >> 1) == entry) { entry = m[j]; m[j] = m[j - 1] << 1; } else break;
                }
            }
            return codes[i];
        }

        public int Decode(PacketReader r)
        {
            if (single >= 0) { r.Skip(Lengths[single]); return single; }
            int e = lut[r.Peek(LutBits)];
            if (e >= 0) { r.Skip(e & 31); return e >> 5; }
            int node = 0;
            while (true)
            {
                if (r.Overrun) return -1;
                int next = tree[node * 2 + r.ReadBit()];
                if (next < 0) return ~next;
                if (next == 0) return -1;
                node = next;
            }
        }
    }

    public sealed class Floor1
    {
        public int[] PartClass; public int[] ClassDims, ClassSubs, ClassMaster; public int[][] SubBooks;
        public int Multiplier; public int[] X; public int[] Sorted, Low, High;
    }

    public sealed class Residue
    {
        public int Type, Begin, End, PartSize, Classifications, ClassBook; public int[][] Books;
    }

    public sealed class Mapping
    {
        public int Submaps; public int[] Magnitude, Angle; public int[] Mux, SubFloor, SubResidue;
    }

    public sealed class VorbisSetup
    {
        public Codebook[] Books; public Floor1[] Floors; public Residue[] Residues; public Mapping[] Mappings;
        public bool[] ModeBlockflag; public int[] ModeMapping; public int ModeBits;

        public static VorbisSetup Parse(byte[] d, int off, int len, int channels, List<byte[]> library)
        {
            var br = new BitReader(d, off, len);
            var s = new VorbisSetup();
            int nb = (int)br.Read(8) + 1;
            s.Books = new Codebook[nb];
            for (int i = 0; i < nb; i++)
            {
                int id = (int)br.Read(10);
                if (id >= library.Count) throw new FormatException("codebook " + id + " not in library");
                s.Books[i] = Codebook.Shared(library[id]);
            }
            int nf = (int)br.Read(6) + 1;
            s.Floors = new Floor1[nf];
            for (int i = 0; i < nf; i++)
            {
                var f = new Floor1();
                int parts = (int)br.Read(5), maxClass = -1;
                f.PartClass = new int[parts];
                for (int p = 0; p < parts; p++) { f.PartClass[p] = (int)br.Read(4); maxClass = Math.Max(maxClass, f.PartClass[p]); }
                int nc = maxClass + 1;
                f.ClassDims = new int[nc]; f.ClassSubs = new int[nc]; f.ClassMaster = new int[nc]; f.SubBooks = new int[nc][];
                for (int c = 0; c < nc; c++)
                {
                    f.ClassDims[c] = (int)br.Read(3) + 1;
                    f.ClassSubs[c] = (int)br.Read(2);
                    if (f.ClassSubs[c] != 0) f.ClassMaster[c] = (int)br.Read(8);
                    f.SubBooks[c] = new int[1 << f.ClassSubs[c]];
                    for (int k = 0; k < f.SubBooks[c].Length; k++) f.SubBooks[c][k] = (int)br.Read(8) - 1;
                }
                f.Multiplier = (int)br.Read(2) + 1;
                int rangebits = (int)br.Read(4);
                var xs = new List<int> { 0, 1 << rangebits };
                foreach (var pc in f.PartClass) for (int k = 0; k < f.ClassDims[pc]; k++) xs.Add((int)br.Read(rangebits));
                f.X = xs.ToArray();
                int n = f.X.Length;
                f.Sorted = new int[n]; for (int k = 0; k < n; k++) f.Sorted[k] = k;
                Array.Sort(f.Sorted, (a, b) => f.X[a].CompareTo(f.X[b]));
                f.Low = new int[n]; f.High = new int[n];
                for (int k = 2; k < n; k++)
                {
                    int lo = 0, hi = 1, lx = -1, hx = int.MaxValue;
                    for (int j = 0; j < k; j++)
                    {
                        if (f.X[j] < f.X[k] && f.X[j] > lx) { lx = f.X[j]; lo = j; }
                        if (f.X[j] > f.X[k] && f.X[j] < hx) { hx = f.X[j]; hi = j; }
                    }
                    f.Low[k] = lo; f.High[k] = hi;
                }
                s.Floors[i] = f;
            }
            int nr = (int)br.Read(6) + 1;
            s.Residues = new Residue[nr];
            for (int i = 0; i < nr; i++)
            {
                var r = new Residue { Type = (int)br.Read(2), Begin = (int)br.Read(24), End = (int)br.Read(24), PartSize = (int)br.Read(24) + 1, Classifications = (int)br.Read(6) + 1, ClassBook = (int)br.Read(8) };
                var cascade = new int[r.Classifications];
                for (int c = 0; c < r.Classifications; c++)
                {
                    int low = (int)br.Read(3), high = br.Flag() ? (int)br.Read(5) : 0;
                    cascade[c] = high << 3 | low;
                }
                r.Books = new int[r.Classifications][];
                for (int c = 0; c < r.Classifications; c++)
                {
                    r.Books[c] = new int[8];
                    for (int k = 0; k < 8; k++) r.Books[c][k] = (cascade[c] >> k & 1) != 0 ? (int)br.Read(8) : -1;
                }
                s.Residues[i] = r;
            }
            int nm = (int)br.Read(6) + 1;
            s.Mappings = new Mapping[nm];
            int chBits = BitReader.ILog((uint)(channels - 1));
            for (int i = 0; i < nm; i++)
            {
                var m = new Mapping { Submaps = br.Flag() ? (int)br.Read(4) + 1 : 1 };
                int steps = br.Flag() ? (int)br.Read(8) + 1 : 0;
                m.Magnitude = new int[steps]; m.Angle = new int[steps];
                for (int k = 0; k < steps; k++) { m.Magnitude[k] = (int)br.Read(chBits); m.Angle[k] = (int)br.Read(chBits); }
                if (br.Read(2) != 0) throw new FormatException("bad mapping reserved bits");
                m.Mux = new int[channels];
                if (m.Submaps > 1) for (int c = 0; c < channels; c++) m.Mux[c] = (int)br.Read(4);
                m.SubFloor = new int[m.Submaps]; m.SubResidue = new int[m.Submaps];
                for (int k = 0; k < m.Submaps; k++) { br.Read(8); m.SubFloor[k] = (int)br.Read(8); m.SubResidue[k] = (int)br.Read(8); }
                s.Mappings[i] = m;
            }
            int nmodes = (int)br.Read(6) + 1;
            s.ModeBlockflag = new bool[nmodes]; s.ModeMapping = new int[nmodes];
            for (int i = 0; i < nmodes; i++) { s.ModeBlockflag[i] = br.Flag(); s.ModeMapping[i] = (int)br.Read(8); }
            s.ModeBits = BitReader.ILog((uint)(nmodes - 1));
            if (br.Overrun) throw new FormatException("setup packet ended early");
            return s;
        }
    }
}
