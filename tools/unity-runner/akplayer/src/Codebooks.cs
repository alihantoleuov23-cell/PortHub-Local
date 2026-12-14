// Wwise Vorbis setup headers refer to codebooks by number in a fixed library compiled into Wwise.
// PortHub never ships that library: Find() locates it in the game's own copy of libAkSoundEngine.
//
// Compact codebook layout (LSB-first bits):
//   dimensions:4  entries:14  ordered:1
//   ordered:   initial_length-1:5, then counts as in standard Vorbis
//   unordered: length_bits:3 (1..5)  sparse:1, then per entry [used:1 if sparse] length-1:length_bits
//   lookup_type:1; if 1: min:32 max:32 value_bits-1:4 sequence_p:1 then quantvals * value_bits
using System;
using System.Collections.Generic;

namespace PortHub.AkPlayer
{
    public static class Codebooks
    {
        /// <summary>
        /// Finds the codebook library in a 64-bit ELF libAkSoundEngine.so (the game's Linux x86_64 build).
        /// Wwise keeps an array of pointers to the codebooks plus one end pointer; in a shared object those pointers
        /// are R_X86_64_RELATIVE relocations. Take the longest run of consecutive 8-byte slots with increasing
        /// targets where every slice parses as a compact codebook.
        /// </summary>
        public static List<byte[]> FindInElf64(byte[] lib)
        {
            if (lib.Length < 64 || BitConverter.ToUInt32(lib, 0) != 0x464C457F || lib[4] != 2) throw new FormatException("not a 64-bit ELF");
            long shoff = BitConverter.ToInt64(lib, 0x28);
            int shentsize = BitConverter.ToUInt16(lib, 0x3A), shnum = BitConverter.ToUInt16(lib, 0x3C);
            // Load segments map addresses to file offsets.
            long phoff = BitConverter.ToInt64(lib, 0x20); int phentsize = BitConverter.ToUInt16(lib, 0x36), phnum = BitConverter.ToUInt16(lib, 0x38);
            var segs = new List<long[]>();
            for (int i = 0; i < phnum; i++)
            {
                int p = (int)phoff + i * phentsize;
                if (BitConverter.ToUInt32(lib, p) != 1) continue; // PT_LOAD
                segs.Add(new[] { BitConverter.ToInt64(lib, p + 0x10), BitConverter.ToInt64(lib, p + 8), BitConverter.ToInt64(lib, p + 0x20) });
            }
            Func<long, long> toFile = a => { foreach (var s in segs) if (a >= s[0] && a < s[0] + s[2]) return a - s[0] + s[1]; return -1; };
            var relocs = new SortedDictionary<long, long>();  // slot address -> target address
            for (int i = 0; i < shnum; i++)
            {
                int s = (int)shoff + i * shentsize;
                if (BitConverter.ToUInt32(lib, s + 4) != 4) continue; // SHT_RELA
                long off = BitConverter.ToInt64(lib, s + 0x18), size = BitConverter.ToInt64(lib, s + 0x20);
                for (long r = off; r + 24 <= off + size; r += 24)
                    if ((BitConverter.ToUInt64(lib, (int)r + 8) & 0xFFFFFFFF) == 8) // R_X86_64_RELATIVE
                        relocs[BitConverter.ToInt64(lib, (int)r)] = BitConverter.ToInt64(lib, (int)r + 16);
            }
            List<byte[]> best = null;
            var run = new List<long>(); long prevSlot = long.MinValue;
            foreach (var kv in relocs)
            {
                if (kv.Key == prevSlot + 8 && run.Count > 0 && kv.Value > run[run.Count - 1] && kv.Value - run[run.Count - 1] < 8192) run.Add(kv.Value);
                else { best = Better(best, run, lib, toFile); run = new List<long> { kv.Value }; }
                prevSlot = kv.Key;
            }
            best = Better(best, run, lib, toFile);
            if (best == null) throw new FormatException("codebook table not found");
            return best;
        }

        /// <summary>The game's Linux (ELF) or Windows (PE) build of the Wwise sound engine, whichever this is.</summary>
        public static List<byte[]> Find(byte[] lib)
        {
            if (lib.Length > 2 && lib[0] == (byte)'M' && lib[1] == (byte)'Z') return FindInPe64(lib);
            return FindInElf64(lib);
        }

        /// <summary>
        /// Finds the codebook library in a 64-bit Windows AkSoundEngine.dll (Risk of Rain 2 ships only that one).
        /// The pointer array is the same; in a DLL its slots are IMAGE_REL_BASED_DIR64 base relocations, and each
        /// slot holds the codebook's address at the preferred image base.
        /// </summary>
        public static List<byte[]> FindInPe64(byte[] lib)
        {
            int pe = BitConverter.ToInt32(lib, 0x3C);
            if (BitConverter.ToUInt32(lib, pe) != 0x00004550) throw new FormatException("not a PE file");
            int nsec = BitConverter.ToUInt16(lib, pe + 6), optSize = BitConverter.ToUInt16(lib, pe + 20), opt = pe + 24;
            if (BitConverter.ToUInt16(lib, opt) != 0x20B) throw new FormatException("not a 64-bit PE");
            long imageBase = BitConverter.ToInt64(lib, opt + 24);
            int relocRva = BitConverter.ToInt32(lib, opt + 112 + 5 * 8), relocSize = BitConverter.ToInt32(lib, opt + 112 + 5 * 8 + 4);
            var secs = new List<long[]>();   // rva, virtual size, raw offset, raw size
            for (int i = 0; i < nsec; i++)
            {
                int sh = opt + optSize + i * 40;
                secs.Add(new long[] { BitConverter.ToUInt32(lib, sh + 12), BitConverter.ToUInt32(lib, sh + 8), BitConverter.ToUInt32(lib, sh + 20), BitConverter.ToUInt32(lib, sh + 16) });
            }
            Func<long, long> rvaToFile = a => { foreach (var s in secs) if (a >= s[0] && a < s[0] + Math.Max(s[1], s[3]) && a - s[0] < s[3]) return a - s[0] + s[2]; return -1; };
            var relocs = new SortedDictionary<long, long>();  // slot rva -> target rva
            long ro = rvaToFile(relocRva);
            if (ro < 0) throw new FormatException("no base relocations");
            for (long blk = ro; blk + 8 <= ro + relocSize;)
            {
                uint page = BitConverter.ToUInt32(lib, (int)blk); int size = BitConverter.ToInt32(lib, (int)blk + 4);
                if (size < 8) break;
                for (long e = blk + 8; e + 2 <= blk + size; e += 2)
                {
                    int entry = BitConverter.ToUInt16(lib, (int)e);
                    if ((entry >> 12) != 10) continue;   // IMAGE_REL_BASED_DIR64
                    long slot = page + (entry & 0xFFF), fo = rvaToFile(slot);
                    if (fo < 0 || fo + 8 > lib.Length) continue;
                    relocs[slot] = BitConverter.ToInt64(lib, (int)fo) - imageBase;
                }
                blk += size;
            }
            List<byte[]> best = null;
            var run = new List<long>(); long prevSlot = long.MinValue;
            foreach (var kv in relocs)
            {
                if (kv.Key == prevSlot + 8 && run.Count > 0 && kv.Value > run[run.Count - 1] && kv.Value - run[run.Count - 1] < 8192) run.Add(kv.Value);
                else { best = Better(best, run, lib, rvaToFile); run = new List<long> { kv.Value }; }
                prevSlot = kv.Key;
            }
            best = Better(best, run, lib, rvaToFile);
            if (best == null) throw new FormatException("codebook table not found");
            return best;
        }

        static List<byte[]> Better(List<byte[]> best, List<long> run, byte[] lib, Func<long, long> toFile)
        {
            if (run.Count < 100 || (best != null && run.Count - 1 <= best.Count)) return best;
            var books = new List<byte[]>();
            for (int i = 0; i + 1 < run.Count; i++)
            {
                long a = toFile(run[i]), b = toFile(run[i + 1]);
                if (a < 0 || b < 0 || Validate(lib, (int)a, (int)(b - a)) < 0) return best;
                var cb = new byte[b - a]; Buffer.BlockCopy(lib, (int)a, cb, 0, cb.Length); books.Add(cb);
            }
            return books;
        }

        /// <summary>Checks that a compact codebook parses at bit position; returns its end bit or -1.</summary>
        public static long Validate(byte[] d, int off, int len)
        {
            var br = new BitReader(d, off, len);
            int dims = (int)br.Read(4), entries = (int)br.Read(14);
            if (dims == 0 || entries == 0) return -1;
            if (br.Flag())
            {
                int cur = 0, length = (int)br.Read(5) + 1;
                while (cur < entries)
                {
                    int num = (int)br.Read(BitReader.ILog((uint)(entries - cur)));
                    cur += num; length++;
                    if (length > 32 || cur > entries || br.Overrun) return -1;
                }
            }
            else
            {
                int lb = (int)br.Read(3);
                if (lb == 0 || lb > 5) return -1;
                bool sparse = br.Flag();
                int used = 0;
                for (int i = 0; i < entries; i++)
                    if (!sparse || br.Flag()) { br.Read(lb); used++; }
                if (br.Overrun || used == 0) return -1;
            }
            if (br.Flag())
            {
                br.Read(32); br.Read(32);
                int vb = (int)br.Read(4) + 1; br.Read(1);
                long q = Quantvals(entries, dims);
                if (q <= 0 || q > 65536) return -1;
                br.Bit += q * vb;
            }
            if (br.Overrun || br.Bit > ((long)off + len) * 8) return -1;
            return br.Bit;
        }

        /// <summary>Vorbis lookup1_values: largest r with r^dims &lt;= entries.</summary>
        public static int Quantvals(int entries, int dims)
        {
            int r = (int)Math.Floor(Math.Exp(Math.Log(entries) / dims));
            while (Pow(r + 1, dims) <= entries) r++;
            while (r > 0 && Pow(r, dims) > entries) r--;
            return r;
        }
        static long Pow(long b, int e) { long v = 1; for (int i = 0; i < e; i++) { v *= b; if (v > int.MaxValue) return v; } return v; }
    }
}
