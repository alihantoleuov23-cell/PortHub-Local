// PortHub's own reader for Wwise SoundBanks (bank versions 128, Wwise 2017.2, and 150, Wwise 2022.1).
// Written from the file layout only; no Audiokinetic code. Kept to C# that builds against .NET 3.5 (Unity 2017 Mono).
using System;
using System.Collections.Generic;
using System.IO;

namespace PortHub.AkPlayer
{
    public enum HircType : byte
    {
        State = 1, Sound = 2, Action = 3, Event = 4, RanSeqCntr = 5, SwitchCntr = 6, ActorMixer = 7, AudioBus = 8,
        LayerCntr = 9, MusicSegment = 10, MusicTrack = 11, MusicSwitch = 12, MusicRanSeq = 13, Attenuation = 14,
        DialogueEvent = 15, FxShareSet = 16, FxCustom = 17, AuxBus = 18, Lfo = 19, Envelope = 20, AudioDevice = 21,
    }

    /// <summary>One HIRC object: its type, id and the raw body (after the id).</summary>
    public sealed class HircObject
    {
        public HircType Type;
        public uint Id;
        public byte[] Data;   // whole bank buffer
        public int Offset;    // start of the body, just after the 4-byte id
        public int Length;    // body length (without the id)
        public uint Version;  // the bank's version: object layouts differ between 128 and 150
    }

    public sealed class StateGroupInfo
    {
        public uint Id, DefaultMs;
        public readonly List<uint[]> Transitions = new List<uint[]>();   // from, to, ms (0 = any)
        public uint TimeMs(uint from, uint to)
        {
            foreach (var t in Transitions) if ((t[0] == from || t[0] == 0) && (t[1] == to || t[1] == 0)) return t[2];
            return DefaultMs;
        }
    }

    public sealed class Bank
    {
        public uint Version, BankId;
        public readonly Dictionary<uint, HircObject> Objects = new Dictionary<uint, HircObject>();
        // Embedded media: wem id -> (offset, size) inside Data.
        public readonly Dictionary<uint, KeyValuePair<int, int>> Media = new Dictionary<uint, KeyValuePair<int, int>>();
        public byte[] Data;
        // From STMG (Init.bnk): game-parameter defaults and state-group transition times (ms).
        public readonly Dictionary<uint, float> ParamDefaults = new Dictionary<uint, float>();
        public readonly Dictionary<uint, StateGroupInfo> StateGroups = new Dictionary<uint, StateGroupInfo>();

        // Set for a bank read from a file: its embedded media stays there (Media offsets are file offsets) and is read
        // when first played, so the sound data (hundreds of MB in some games) never sits in the managed heap.
        public string File;

        public static Bank Load(string path)
        {
            using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                var b = new Bank { File = path };
                var hdr = new byte[8]; byte[] didx = null; long off = 0, len = f.Length, dataOff = -1;
                while (off + 8 <= len)
                {
                    f.Position = off; ReadFull(f, hdr, 8);
                    uint tag = BitConverter.ToUInt32(hdr, 0);
                    int size = BitConverter.ToInt32(hdr, 4);
                    long body = off + 8;
                    if (tag == 0x41544144) dataOff = body;   // DATA: left in the file
                    else if (tag == 0x44484B42 || tag == 0x58444944 || tag == 0x43524948 || tag == 0x474D5453)
                    {
                        var c = new byte[size]; ReadFull(f, c, size); b.Data = c;
                        switch (tag)
                        {
                            case 0x44484B42: b.Version = BitConverter.ToUInt32(c, 0); b.BankId = BitConverter.ToUInt32(c, 4); break;
                            case 0x58444944: didx = c; break;
                            case 0x43524948: b.ReadHirc(0); break;
                            case 0x474D5453: b.ReadStmg(0, size); break;
                        }
                    }
                    off = body + size;
                }
                b.Data = null;
                if (didx != null && dataOff >= 0)
                    for (int i = 0; i + 12 <= didx.Length; i += 12)
                        b.Media[BitConverter.ToUInt32(didx, i)] = new KeyValuePair<int, int>((int)(dataOff + BitConverter.ToInt32(didx, i + 4)), BitConverter.ToInt32(didx, i + 8));
                return b;
            }
        }

        static void ReadFull(Stream f, byte[] buf, int n)
        {
            int got = 0;
            while (got < n) { int r = f.Read(buf, got, n - got); if (r <= 0) throw new EndOfStreamException(); got += r; }
        }

        /// <summary>The bytes of one embedded media file (from memory, or read from the bank file).</summary>
        public byte[] ReadMedia(uint id, out int offset)
        {
            var m = Media[id];
            if (File == null) { offset = m.Key; return Data; }
            offset = 0;
            var buf = new byte[m.Value];
            using (var f = new FileStream(File, FileMode.Open, FileAccess.Read, FileShare.Read)) { f.Position = m.Key; ReadFull(f, buf, m.Value); }
            return buf;
        }

        public static Bank Parse(byte[] d)
        {
            var b = new Bank { Data = d };
            int off = 0, didxOff = -1, didxLen = 0, dataOff = -1;
            while (off + 8 <= d.Length)
            {
                uint tag = BitConverter.ToUInt32(d, off);
                int size = BitConverter.ToInt32(d, off + 4);
                int body = off + 8;
                switch (tag)
                {
                    case 0x44484B42: // BKHD
                        b.Version = BitConverter.ToUInt32(d, body);
                        b.BankId = BitConverter.ToUInt32(d, body + 4);
                        break;
                    case 0x58444944: didxOff = body; didxLen = size; break; // DIDX
                    case 0x41544144: dataOff = body; break;                 // DATA
                    case 0x43524948: b.ReadHirc(body); break;               // HIRC
                    case 0x474D5453: b.ReadStmg(body, size); break;         // STMG
                }
                off = body + size;
            }
            if (didxOff >= 0 && dataOff >= 0)
                for (int i = 0; i + 12 <= didxLen; i += 12)
                {
                    uint id = BitConverter.ToUInt32(d, didxOff + i);
                    int mo = BitConverter.ToInt32(d, didxOff + i + 4), ms = BitConverter.ToInt32(d, didxOff + i + 8);
                    b.Media[id] = new KeyValuePair<int, int>(dataOff + mo, ms);
                }
            return b;
        }

        void ReadStmg(int o, int size)
        {
            var r = new Reader(Data, o);
            if (Version > 140) r.U16();                // filter behavior
            r.F32(); r.U16(); r.U16();                 // volume threshold, max voices, max virtual voices
            uint n = r.U32();
            for (uint i = 0; i < n; i++)
            {
                var g = new StateGroupInfo { Id = r.U32(), DefaultMs = r.U32() };
                uint t = r.U32();
                for (uint k = 0; k < t; k++) { uint from = r.U32(), to = r.U32(), ms = r.U32(); g.Transitions.Add(new uint[] { from, to, ms }); }
                StateGroups[g.Id] = g;
            }
            n = r.U32();                               // switch groups driven by game parameters
            for (uint i = 0; i < n; i++) { r.U32(); r.U32(); r.U8(); uint np = r.U32(); r.Skip((int)np * 12); }
            n = r.U32();
            for (uint i = 0; i < n; i++)
            {
                uint id = r.U32(); float def = r.F32(); r.U32(); r.F32(); r.F32(); r.U8();
                ParamDefaults[id] = def;
            }
        }

        void ReadHirc(int o)
        {
            uint n = BitConverter.ToUInt32(Data, o);
            int i = o + 4;
            for (uint k = 0; k < n; k++)
            {
                var t = (HircType)Data[i];
                int size = BitConverter.ToInt32(Data, i + 1);
                var obj = new HircObject { Type = t, Id = BitConverter.ToUInt32(Data, i + 5), Data = Data, Offset = i + 9, Length = size - 4, Version = Version };
                Objects[obj.Id] = obj;   // ids are unique per bank; a later bank may replace one
                i += 5 + size;
            }
        }

        public HircObject Get(uint id) { HircObject o; return Objects.TryGetValue(id, out o) ? o : null; }
    }

    /// <summary>Little-endian cursor over a byte buffer.</summary>
    public struct Reader
    {
        public byte[] D; public int P;
        public Reader(byte[] d, int p) { D = d; P = p; }
        public byte U8() { return D[P++]; }
        public ushort U16() { var v = BitConverter.ToUInt16(D, P); P += 2; return v; }
        public short S16() { var v = BitConverter.ToInt16(D, P); P += 2; return v; }
        public uint U32() { var v = BitConverter.ToUInt32(D, P); P += 4; return v; }
        public int S32() { var v = BitConverter.ToInt32(D, P); P += 4; return v; }
        public float F32() { var v = BitConverter.ToSingle(D, P); P += 4; return v; }
        public double F64() { var v = BitConverter.ToDouble(D, P); P += 8; return v; }
        public void Skip(int n) { P += n; }
        /// <summary>Variable-length count or id: 7 bits per byte, high bit set on all but the last, most significant first.</summary>
        public uint Var() { uint v = 0; byte b; int guard = 0; do { b = D[P++]; v = (v << 7) | (uint)(b & 0x7F); } while ((b & 0x80) != 0 && ++guard < 5); return v; }
        /// <summary>Zero-terminated string (skipped).</summary>
        public void SkipStz() { while (D[P++] != 0) { } }
    }
}
