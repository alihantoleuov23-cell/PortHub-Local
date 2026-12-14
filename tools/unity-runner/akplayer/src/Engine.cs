// PortHub's sound engine: plays Wwise events from the game's own banks.
// Threading: game-thread calls queue commands; Render (audio thread) runs them, then mixes. Callbacks are queued
// back for the game thread to collect.
using System;
using System.Collections.Generic;

namespace PortHub.AkPlayer
{
    public sealed class GameObj
    {
        public ulong Id;
        public readonly Dictionary<uint, uint> Switches = new Dictionary<uint, uint>();
        public readonly Dictionary<uint, float> Rtpcs = new Dictionary<uint, float>();
        public readonly Dictionary<uint, int> SeqPos = new Dictionary<uint, int>();
        public readonly Dictionary<uint, List<int>> Recent = new Dictionary<uint, List<int>>();
        public float X, Y, Z;
        public float FX, FY, FZ = 1, TX, TY = 1, TZ;   // orientation: front and top
    }

    public sealed class Playing
    {
        public uint Id, EventId; public ulong Go; public uint Flags; public int Cookie;
        public int Active;          // voices + pending work
        public bool Ended;
    }

    public struct Callback { public uint Type; public uint PlayingId, EventId; public ulong Go; public int Cookie; public uint BankId; public int Result; }

    /// <summary>One instantiation of a node (and everything it starts), so Stop can find and cancel it.</summary>
    public sealed class Instance
    {
        public uint NodeId; public Instance Parent; public Playing Owner; public GameObj Go;
        public bool Stopped;
        public bool Under(uint id) { for (var i = this; i != null; i = i.Parent) if (i.NodeId == id) return true; return false; }
    }

    public sealed partial class Engine
    {
        public readonly int Rate;
        public readonly MediaLibrary Media = new MediaLibrary();
        readonly Dictionary<uint, object> objs = new Dictionary<uint, object>();
        readonly Dictionary<uint, uint> states = new Dictionary<uint, uint>();
        readonly Dictionary<uint, float> globalRtpc = new Dictionary<uint, float>();
        readonly Dictionary<uint, float> paramDefaults = new Dictionary<uint, float>();
        readonly Dictionary<uint, StateGroupInfo> stateGroups = new Dictionary<uint, StateGroupInfo>();
        struct StateFade { public uint From; public long Start, Len; }
        readonly Dictionary<uint, StateFade> stateFades = new Dictionary<uint, StateFade>();
        readonly Dictionary<ulong, GameObj> gos = new Dictionary<ulong, GameObj>();
        readonly List<Voice> voices = new List<Voice>();
        readonly List<KeyValuePair<long, Action>> sched = new List<KeyValuePair<long, Action>>();
        readonly Queue<Action> commands = new Queue<Action>();
        readonly Queue<Callback> callbacks = new Queue<Callback>();
        readonly Dictionary<uint, Playing> playing = new Dictionary<uint, Playing>();
        readonly Random rnd = new Random();
        uint nextPlayingId = 1;
        public long Now;            // in output frames
        public float MasterGain = 1f;

        public const uint CbEndOfEvent = 0x1, CbMarker = 0x4, CbDuration = 0x8, CbMusicSyncBeat = 0x100, CbMusicSyncBar = 0x200,
            CbMusicSyncEntry = 0x400, CbMusicSyncExit = 0x800, CbMusicSyncGrid = 0x1000, CbMusicSyncUserCue = 0x2000, CbMusicSyncPoint = 0x4000;

        public Engine(int rate) { Rate = rate; }

        // ---------------- game-thread API ----------------

        public void LoadBank(Bank b)
        {
            Media.AddBank(b);
            var parsed = new List<KeyValuePair<uint, object>>();
            foreach (var o in b.Objects.Values)
            {
                object p;
                try { p = HircParser.Parse(o); } catch { continue; }
                if (p != null) parsed.Add(new KeyValuePair<uint, object>(o.Id, p));
            }
            Enqueue(() =>
            {
                foreach (var kv in parsed) objs[kv.Key] = kv.Value;
                foreach (var kv in b.ParamDefaults) paramDefaults[kv.Key] = kv.Value;
                foreach (var kv in b.StateGroups) stateGroups[kv.Key] = kv.Value;
            });
        }

        public static uint Hash(string name)
        {
            uint h = 2166136261;
            foreach (char ch in name.ToLowerInvariant()) { h *= 16777619; h ^= (byte)ch; }
            return h;
        }

        public uint PostEvent(uint eventId, ulong go, uint flags, int cookie)
        {
            uint pid;
            lock (commands) pid = nextPlayingId++;
            Enqueue(() => DoPostEvent(eventId, go, flags, cookie, pid));
            return pid;
        }

        public void SetState(uint group, uint state) { Enqueue(() => DoSetState(group, state)); }
        public void SetSwitch(uint group, uint value, ulong go) { Enqueue(() => Go(go).Switches[group] = value); }
        public void SetRtpc(uint id, float value, ulong go)
        {
            Enqueue(() => { if (go == 0 || go == ulong.MaxValue) globalRtpc[id] = value; else Go(go).Rtpcs[id] = value; });
        }
        public void ResetRtpc(uint id, ulong go)
        {
            Enqueue(() => { if (go == 0 || go == ulong.MaxValue) globalRtpc.Remove(id); else Go(go).Rtpcs.Remove(id); });
        }
        public void SetPosition(ulong go, float x, float y, float z) { Enqueue(() => { var g = Go(go); g.X = x; g.Y = y; g.Z = z; }); }
        // Like Wwise: sounds already playing on the object carry on at its last position; only the object is forgotten.
        public void UnregisterGameObj(ulong go) { Enqueue(() => gos.Remove(go)); }
        public void StopAll(ulong go) { Enqueue(() => StopMatching(null, go, go != ulong.MaxValue, 0)); }
        public void StopPlayingId(uint pid, int fadeMs) { Enqueue(() => { foreach (var v in voices) if (v.Inst.Owner.Id == pid) v.Stop(fadeMs * Rate / 1000); musicStopPlaying(pid, fadeMs); }); }

        /// <summary>ExecuteActionOnEvent: 0 stop, 1 pause, 2 resume, 3 break, 4 release envelope.</summary>
        public void ExecuteActionOnEvent(uint eventId, int action, ulong go, int fadeMs)
        {
            Enqueue(() =>
            {
                object o; if (!objs.TryGetValue(eventId, out o) || !(o is EventObj)) return;
                foreach (var aid in ((EventObj)o).Actions)
                {
                    var a = Get<ActionObj>(aid); if (a == null || a.Kind != 4) continue;
                    if (action == 0) StopMatching(a.Target, go, go != ulong.MaxValue, fadeMs);
                    else if (action == 1 || action == 2) PauseMatching(a.Target, go != ulong.MaxValue ? go : (ulong?)null, action == 1);
                }
            });
        }

        public bool TryGetCallback(out Callback cb)
        {
            lock (callbacks) { if (callbacks.Count > 0) { cb = callbacks.Dequeue(); return true; } }
            cb = default(Callback); return false;
        }
        public void QueueCallback(Callback cb) { lock (callbacks) callbacks.Enqueue(cb); }

        void Enqueue(Action a) { lock (commands) commands.Enqueue(a); }

        // ---------------- audio thread ----------------

        const int SubBlock = 256;
        float[] mixTmp = new float[0];

        public void Render(float[] outBuf, int frames)
        {
            while (true)
            {
                Action a;
                lock (commands) { if (commands.Count == 0) break; a = commands.Dequeue(); }
                try { a(); } catch (Exception e) { Log("command failed: " + e); }
            }
            Array.Clear(outBuf, 0, frames * 2);
            int done = 0;
            while (done < frames)
            {
                int n = Math.Min(SubBlock, frames - done);
                RunScheduled(Now + n);
                MusicUpdate();
                UpdateHdr(n);
                for (int i = 0; i < voices.Count; i++)
                {
                    var v = voices[i];
                    try { v.Mix(this, outBuf, done, n); }
                    catch (Exception e) { Log("voice failed: " + e.Message); v.Finished = true; }
                }
                for (int i = voices.Count - 1; i >= 0; i--)
                    if (voices[i].Finished) { var v = voices[i]; voices.RemoveAt(i); VoiceEnded(v); }
                Now += n; done += n;
            }
            // master gain, then a soft knee above 0.85 so hot peaks round off instead of clipping
            for (int i = 0; i < frames * 2; i++)
            {
                float x = outBuf[i] * MasterGain, ax = Math.Abs(x);
                if (ax > 0.85f) { float over = ax - 0.85f; ax = 0.85f + 0.15f * over / (over + 0.15f); x = x < 0 ? -ax : ax; }
                outBuf[i] = x;
            }
        }

        // ---------------- HDR ----------------
        // A bus with HDR on turns everything routed through it down while a loud sound plays: the window top follows the
        // loudest voice (its volume arriving at the bus plus its media's loudness envelope), jumping up at once and falling
        // back over the release time. Above the threshold, all voices on the bus drop by (top - threshold) * (1 - 1/ratio).
        readonly Dictionary<uint, float> hdrTop = new Dictionary<uint, float>();
        readonly Dictionary<uint, float> hdrLoudest = new Dictionary<uint, float>();

        void UpdateHdr(int frames)
        {
            hdrLoudest.Clear();
            for (int i = 0; i < voices.Count; i++)
            {
                var v = voices[i];
                if (v.HdrBus == 0 || v.Finished || v.Paused || v.StartAt > Now) continue;
                float cur; if (!hdrLoudest.TryGetValue(v.HdrBus, out cur) || v.HdrLevel > cur) hdrLoudest[v.HdrBus] = v.HdrLevel;
            }
            foreach (var kv in hdrLoudest) if (!hdrTop.ContainsKey(kv.Key)) hdrTop[kv.Key] = -200f;
            var keys = new List<uint>(hdrTop.Keys);
            foreach (var id in keys)
            {
                var b = Get<BusNode>(id); if (b == null) continue;
                float target; if (!hdrLoudest.TryGetValue(id, out target)) target = -200f;
                float top = hdrTop[id];
                if (target >= top) top = target;
                else
                {
                    float rel = Math.Max(0.01f, b.Props.F(PropId.HdrRelease, 0.5f));
                    float k = (float)Math.Exp(-frames / (double)Rate / rel);
                    float floor = b.Props.F(PropId.HdrThreshold, 0) - 1;
                    top = Math.Max(target, Math.Max(floor, target + (top - target) * k));
                }
                hdrTop[id] = top;
            }
        }

        /// <summary>Gain (dB, 0 or negative) the HDR bus applies right now.</summary>
        public float HdrGain(uint bus)
        {
            float top; if (bus == 0 || !hdrTop.TryGetValue(bus, out top)) return 0;
            var b = Get<BusNode>(bus); if (b == null) return 0;
            float thr = b.Props.F(PropId.HdrThreshold, 0), ratio = Math.Max(1f, b.Props.F(PropId.HdrRatio, 16));
            return top <= thr ? 0 : -(top - thr) * (1 - 1 / ratio);
        }

        void RunScheduled(long until)
        {
            for (int guard = 0; guard < 1000; guard++)
            {
                int best = -1;
                for (int i = 0; i < sched.Count; i++) if (sched[i].Key < until && (best < 0 || sched[i].Key < sched[best].Key)) best = i;
                if (best < 0) return;
                var a = sched[best].Value; sched.RemoveAt(best);
                try { a(); } catch (Exception e) { Log("scheduled failed: " + e); }
            }
        }

        public void At(long time, Action a) { sched.Add(new KeyValuePair<long, Action>(time, a)); }
        public long Ms(double ms) { return (long)(ms * Rate / 1000.0); }

        public static Action<string> Logger;
        public static void Log(string s) { var l = Logger; if (l != null) l(s); }

        public GameObj Go(ulong id)
        {
            GameObj g;
            if (!gos.TryGetValue(id, out g)) { g = new GameObj { Id = id }; gos[id] = g; }
            return g;
        }

        public string DebugVoices()
        {
            var sb = new System.Text.StringBuilder();
            foreach (var v in voices) sb.Append(v.Describe(this)).Append("; ");
            return voices.Count + " voices: " + sb;
        }

        public T Get<T>(uint id) where T : class { object o; return objs.TryGetValue(id, out o) ? o as T : null; }

        // ---------------- events and actions ----------------

        void DoPostEvent(uint eventId, ulong go, uint flags, int cookie, uint pid)
        {
            var e = Get<EventObj>(eventId);
            var p = new Playing { Id = pid, EventId = eventId, Go = go, Flags = flags, Cookie = cookie };
            playing[pid] = p;
            if (e == null) { Log("unknown event " + eventId); EndCheck(p); return; }
            foreach (var aid in e.Actions)
            {
                var a = Get<ActionObj>(aid);
                if (a == null) continue;
                long delay = Ms(a.Props.I(PropId.Delay, 0));
                float dmin, dmax;
                if (a.Props.Range(PropId.Delay, out dmin, out dmax)) delay += Ms(dmin + rnd.NextDouble() * (dmax - dmin));
                if (delay <= 0) RunAction(a, p);
                else { p.Active++; At(Now + delay, () => { p.Active--; RunAction(a, p); EndCheck(p); }); }
            }
            EndCheck(p);
        }

        void RunAction(ActionObj a, Playing p)
        {
            int fade = a.Props.I(PropId.TransitionTime, 0);
            bool objScope = (a.Scope & 1) != 0;   // odd scopes (x03, x05, x07) target the posting game object
            switch (a.Kind)
            {
                case 0x04: case 0x05:
                {
                    float prob = a.Props.F(PropId.Probability, 100f);
                    if (prob < 100f && rnd.NextDouble() * 100 >= prob) return;
                    Play(a.Target, new Instance { NodeId = 0, Owner = p, Go = Go(p.Go) }, null, Now, fade);
                    break;
                }
                case 0x01:
                    if (a.Scope >= 4) StopMatching(null, p.Go, objScope, fade, a.Except);
                    else StopMatching(a.Target, p.Go, objScope, fade);
                    break;
                case 0x02: case 0x03:
                    if (a.Scope >= 4) PauseMatching(null, objScope ? p.Go : (ulong?)null, a.Kind == 0x02);
                    else PauseMatching(a.Target, objScope ? p.Go : (ulong?)null, a.Kind == 0x02);
                    break;
                case 0x12: DoSetState(a.Group, a.Value); break;
                case 0x19: Go(p.Go).Switches[a.Group] = a.Value; break;
                case 0x13:
                    if (objScope) Go(p.Go).Rtpcs[a.Target] = a.ValueBase; else globalRtpc[a.Target] = a.ValueBase;
                    break;
                case 0x14:
                    if (objScope) Go(p.Go).Rtpcs.Remove(a.Target); else globalRtpc.Remove(a.Target);
                    break;
                case 0x08: case 0x0A: case 0x0C: case 0x0E:      // set pitch / volume / bus volume / LPF
                {
                    float v = a.ValueBase;
                    if (a.ValueMax > a.ValueMin) v += a.ValueMin + (float)rnd.NextDouble() * (a.ValueMax - a.ValueMin);
                    SetOverride(a.Kind, a.Target, objScope ? p.Go : ulong.MaxValue, v, a.ValueMeasure == 2, fade);
                    break;
                }
                case 0x09: case 0x0B: case 0x0D: case 0x0F:      // reset them
                    SetOverride(a.Kind - 1, a.Target, objScope ? p.Go : ulong.MaxValue, 0, false, fade);
                    break;
                default: break;
            }
        }

        void DoSetState(uint group, uint state)
        {
            uint old; states.TryGetValue(group, out old);
            if (old == state) return;
            states[group] = state;
            StateGroupInfo info;
            uint ms = stateGroups.TryGetValue(group, out info) ? info.TimeMs(old, state) : 0;
            if (ms > 0) stateFades[group] = new StateFade { From = old, Start = Now, Len = (long)ms * Rate / 1000 };
            else stateFades.Remove(group);
            MusicOnGroupChanged(group);
        }

        public uint StateOf(uint group) { uint s; return states.TryGetValue(group, out s) ? s : 0; }

        void StopMatching(uint? target, ulong go, bool objScope, int fadeMs, List<uint> except = null)
        {
            int fade = fadeMs * Rate / 1000;
            foreach (var v in voices)
            {
                if (objScope && v.Inst.Go.Id != go) continue;
                if (target.HasValue && !v.Inst.Under(target.Value)) continue;
                if (except != null && except.Exists(x => v.Inst.Under(x))) continue;
                v.Stop(fade);
            }
            foreach (var i in liveInstances)
            {
                if (objScope && i.Go.Id != go) continue;
                if (target.HasValue && !i.Under(target.Value)) continue;
                i.Stopped = true;
            }
            MusicStop(target, objScope ? go : (ulong?)null, fadeMs);
        }

        void PauseMatching(uint? target, ulong? go, bool pause)
        {
            foreach (var v in voices)
            {
                if (go.HasValue && v.Inst.Go.Id != go.Value) continue;
                if (target.HasValue && !v.Inst.Under(target.Value)) continue;
                v.Paused = pause;
            }
        }

        void EndCheck(Playing p)
        {
            if (p.Ended || p.Active > 0) return;
            p.Ended = true; playing.Remove(p.Id);
            if ((p.Flags & CbEndOfEvent) != 0) QueueCallback(new Callback { Type = CbEndOfEvent, PlayingId = p.Id, EventId = p.EventId, Go = p.Go, Cookie = p.Cookie });
        }

        void VoiceEnded(Voice v)
        {
            var p = v.Inst.Owner; p.Active--;
            var done = v.OnDone; v.OnDone = null;
            if (done != null) done();
            EndCheck(p);
        }

        // ---------------- node instantiation ----------------

        readonly List<Instance> liveInstances = new List<Instance>();

        /// <summary>Plays node id at time 'at'. onDone runs once everything it started has finished (or was stopped).</summary>
        public void Play(uint id, Instance parent, Action onDone, long at, int fadeInMs)
        {
            object o; objs.TryGetValue(id, out o);
            var inst = new Instance { NodeId = id, Parent = parent, Owner = parent.Owner, Go = parent.Go };
            Action done = onDone ?? (() => { });
            if (parent.Stopped) { done(); return; }
            if (o is SoundNode) { StartSound((SoundNode)o, inst, done, at, fadeInMs); return; }
            if (o is RanSeqNode) { PlayRanSeq((RanSeqNode)o, inst, done, at, fadeInMs); return; }
            if (o is SwitchNode)
            {
                var s = (SwitchNode)o;
                uint val = s.GroupType == 1 ? StateOf(s.GroupId) : SwitchOf(inst.Go, s.GroupId, s.DefaultSwitch);
                uint[] items;
                if (!s.Assign.TryGetValue(val, out items) && !s.Assign.TryGetValue(s.DefaultSwitch, out items)) { done(); return; }
                PlayAll(items, inst, done, at, fadeInMs);
                return;
            }
            if (o is LayerNode) { PlayAll(((LayerNode)o).Children, inst, done, at, fadeInMs); return; }
            if (o is MusicNode) { MusicPlay((MusicNode)o, inst, done, at, fadeInMs); return; }
            done();
        }

        public uint SwitchOf(GameObj go, uint group, uint def)
        {
            uint v; return go.Switches.TryGetValue(group, out v) ? v : def;
        }

        void PlayAll(uint[] ids, Instance inst, Action done, long at, int fadeInMs)
        {
            if (ids.Length == 0) { done(); return; }
            int left = ids.Length;
            inst.Owner.Active++;
            Action one = () => { if (--left == 0) { inst.Owner.Active--; done(); EndCheck(inst.Owner); } };
            foreach (var c in ids) Play(c, inst, one, at, fadeInMs);
        }

        int PickRandom(RanSeqNode n, GameObj go)
        {
            int count = n.PlayIds.Length;
            List<int> recent;
            if (!go.Recent.TryGetValue(n.Id, out recent)) { recent = new List<int>(); go.Recent[n.Id] = recent; }
            int avoid = Math.Min(n.AvoidRepeat, count - 1);
            if (n.RandomMode == 1 && recent.Count >= count) recent.Clear();          // shuffle: each once per cycle
            double total = 0;
            for (int i = 0; i < count; i++) if (!recent.Contains(i)) total += Math.Max(1, n.Weights[i]);
            double r = rnd.NextDouble() * total; int pick = 0;
            for (int i = 0; i < count; i++)
            {
                if (recent.Contains(i)) continue;
                r -= Math.Max(1, n.Weights[i]); pick = i;
                if (r <= 0) break;
            }
            recent.Add(pick);
            int keep = n.RandomMode == 1 ? count : avoid;
            while (recent.Count > keep) recent.RemoveAt(0);
            return pick;
        }

        int PickNext(RanSeqNode n, GameObj go)
        {
            if (!n.IsSequence) return PickRandom(n, go);
            int pos; go.SeqPos.TryGetValue(n.Id, out pos);
            if (pos >= n.PlayIds.Length) pos = 0;
            go.SeqPos[n.Id] = pos + 1;
            return pos;
        }

        void PlayRanSeq(RanSeqNode n, Instance inst, Action done, long at, int fadeInMs)
        {
            if (n.PlayIds.Length == 0) { done(); return; }
            if (!n.IsContinuous) { Play(n.PlayIds[PickNext(n, inst.Go)], inst, done, at, fadeInMs); return; }
            // continuous: play the list item after item, looping LoopCount times (0 = forever)
            liveInstances.Add(inst);
            inst.Owner.Active++;
            int loopsLeft = n.LoopCount == 0 ? -1 : n.LoopCount;
            int index = 0;
            if (n.IsSequence) inst.Go.SeqPos[n.Id] = 0;
            Action finish = () => { liveInstances.Remove(inst); inst.Owner.Active--; done(); EndCheck(inst.Owner); };
            Action next = null;
            next = () =>
            {
                if (inst.Stopped) { finish(); return; }
                if (index >= n.PlayIds.Length)
                {
                    if (loopsLeft > 0) loopsLeft--;
                    if (loopsLeft == 0) { finish(); return; }
                    index = 0;
                }
                int pick = n.IsSequence ? index : PickRandom(n, inst.Go);
                index++;
                long gap = n.TransitionMode == 2 || n.TransitionMode == 4 ? Ms(n.TransitionTime) : 0;
                if (n.TransitionMode == 4)
                {   // trigger rate: start the next item on a timer, independent of when this one ends
                    Play(n.PlayIds[pick], inst, null, Now, 0);
                    At(Now + Math.Max(gap, Ms(10)), next);
                }
                else Play(n.PlayIds[pick], inst, () => { if (gap > 0) At(Now + gap, next); else next(); }, Now, 0);
            };
            if (at > Now) At(at, next); else next();
        }

        void StartSound(SoundNode s, Instance inst, Action done, long at, int fadeInMs)
        {
            var src = Media.Open(s.SourceId);
            if (src == null) { Log("no media " + s.SourceId + " for sound " + s.Id); done(); return; }
            float initialDelay = 0;
            for (uint nid = s.Id, guard = 0; nid != 0 && guard < 32; guard++) { var nn = Get<Node>(nid); if (nn == null) break; initialDelay += nn.Props.F(PropId.InitialDelay, 0); nid = nn.ParentId; }
            var v = new Voice(src, s, inst, this) { OnDone = done, StartAt = at + (long)(initialDelay * Rate) };
            int loop = s.Props.Has(PropId.Loop) ? s.Props.I(PropId.Loop, 1) : 1;
            v.LoopsLeft = loop == 0 ? -1 : loop - 1;
            v.RandomizeFrom(this, rnd);
            if (fadeInMs > 0) v.FadeIn(fadeInMs * Rate / 1000);
            inst.Owner.Active++;
            voices.Add(v);
        }

        // ---------------- parameters ----------------

        /// <summary>Volume (dB), pitch (cents) and LPF for a node chain: props, states and game parameters, then the bus chain.</summary>
        public void Params(uint nodeId, GameObj go, out float volDb, out float pitch, out float lpf)
        { uint hb; float pre, hpf; Params(nodeId, go, out volDb, out pitch, out lpf, out hb, out pre, out hpf); }

        /// <summary>Also gives the first HDR bus on the way out and the volume (dB) arriving at it.</summary>
        public void Params(uint nodeId, GameObj go, out float volDb, out float pitch, out float lpf, out uint hdrBus, out float preHdrDb, out float hpf)
        {
            volDb = 0; pitch = 0; lpf = 0; hdrBus = 0; preHdrDb = 0; hpfAcc = 0;
            uint bus = 0;
            for (int guard = 0; nodeId != 0 && guard < 32; guard++)
            {
                var n = Get<Node>(nodeId); if (n == null) break;
                volDb += n.Props.F(PropId.Volume, 0) + n.Props.F(PropId.MakeUpGain, 0);
                pitch += n.Props.F(PropId.Pitch, 0);
                lpf += n.Props.F(PropId.Lpf, 0); hpfAcc += n.Props.F(PropId.Hpf, 0);
                Dynamic(n, go, ref volDb, ref pitch, ref lpf);
                ActionOverrides(n.Id, go, ref volDb, ref pitch, ref lpf);
                if (bus == 0 && n.BusId != 0) bus = n.BusId;
                nodeId = n.ParentId;
            }
            for (int guard = 0; bus != 0 && guard < 16; guard++)
            {
                var b = Get<BusNode>(bus); if (b == null) break;
                if (hdrBus == 0 && (b.HdrBits & 1) != 0) { hdrBus = b.Id; preHdrDb = volDb; }
                volDb += b.Props.F(PropId.Volume, 0) + b.Props.F(PropId.BusVolume, 0);
                pitch += b.Props.F(PropId.Pitch, 0);
                lpf += b.Props.F(PropId.Lpf, 0); hpfAcc += b.Props.F(PropId.Hpf, 0);
                Dynamic(b, go, ref volDb, ref pitch, ref lpf);
                ActionOverrides(b.Id, go, ref volDb, ref pitch, ref lpf);
                bus = b.ParentId;
            }
            hpf = hpfAcc;
        }

        float hpfAcc;  // high-pass total, gathered alongside the other parameters (audio thread only)

        // Parameter ids used by states and game-parameter curves: 0 volume, 2 pitch, 3 LPF, 4 HPF, 5 bus volume, 6 make-up gain.
        void Dynamic(Node n, GameObj go, ref float vol, ref float pitch, ref float lpf)
        {
            foreach (var sg in n.States)
            {
                StateFade f; float t = 1;
                if (stateFades.TryGetValue(sg.GroupId, out f))
                {
                    if (Now >= f.Start + f.Len) stateFades.Remove(sg.GroupId);
                    else t = (float)(Now - f.Start) / f.Len;
                }
                StateProps(sg, StateOf(sg.GroupId), t, ref vol, ref pitch, ref lpf);
                if (t < 1) StateProps(sg, f.From, 1 - t, ref vol, ref pitch, ref lpf);
            }
            foreach (var c in n.Rtpcs)
            {
                float val;
                if (!go.Rtpcs.TryGetValue(c.RtpcId, out val) && !globalRtpc.TryGetValue(c.RtpcId, out val) && !paramDefaults.TryGetValue(c.RtpcId, out val)) continue;
                Apply((int)c.ParamId, c.Eval(val), ref vol, ref pitch, ref lpf);
            }
        }

        // Volume/pitch/LPF changes made by actions, per target node and game object (ulong.MaxValue = global).
        sealed class Override { public float From, To; public long Start, Len; public float At(long now) { return Len <= 0 || now >= Start + Len ? To : From + (To - From) * (now - Start) / Len; } }
        readonly Dictionary<int, Dictionary<uint, Dictionary<ulong, Override>>> overrides = new Dictionary<int, Dictionary<uint, Dictionary<ulong, Override>>>();

        void SetOverride(int kind, uint target, ulong go, float value, bool offset, int fadeMs)
        {
            Dictionary<uint, Dictionary<ulong, Override>> byTarget;
            if (!overrides.TryGetValue(kind, out byTarget)) overrides[kind] = byTarget = new Dictionary<uint, Dictionary<ulong, Override>>();
            Dictionary<ulong, Override> byGo;
            if (!byTarget.TryGetValue(target, out byGo)) byTarget[target] = byGo = new Dictionary<ulong, Override>();
            Override o; float cur = byGo.TryGetValue(go, out o) ? o.At(Now) : 0;
            byGo[go] = new Override { From = cur, To = offset ? cur + value : value, Start = Now, Len = (long)fadeMs * Rate / 1000 };
        }

        float OverrideOf(int kind, uint target, ulong go)
        {
            Dictionary<uint, Dictionary<ulong, Override>> byTarget; Dictionary<ulong, Override> byGo; Override o;
            if (!overrides.TryGetValue(kind, out byTarget) || !byTarget.TryGetValue(target, out byGo)) return 0;
            float v = 0;
            if (byGo.TryGetValue(go, out o)) v += o.At(Now);
            if (go != ulong.MaxValue && byGo.TryGetValue(ulong.MaxValue, out o)) v += o.At(Now);
            return v;
        }

        void ActionOverrides(uint id, GameObj go, ref float vol, ref float pitch, ref float lpf)
        {
            if (overrides.Count == 0) return;
            vol += OverrideOf(0x0A, id, go.Id) + OverrideOf(0x0C, id, go.Id);
            pitch += OverrideOf(0x08, id, go.Id);
            lpf += OverrideOf(0x0E, id, go.Id);
        }

        void StateProps(StateGroupRef sg, uint state, float weight, ref float vol, ref float pitch, ref float lpf)
        {
            for (int k = 0; k < sg.States.Length; k++)
                if (sg.States[k] == state)
                {
                    var props = sg.Inline != null ? sg.Inline[k] : null;
                    if (props == null) { var st = Get<StateObj>(sg.StateObjs[k]); if (st != null) props = st.Props; }
                    if (props != null) foreach (var kv in props) Apply(kv.Key, kv.Value * weight, ref vol, ref pitch, ref lpf);
                    return;
                }
        }

        void Apply(int param, float v, ref float vol, ref float pitch, ref float lpf)
        {
            switch (param)
            {
                case 4: hpfAcc += v; break;
                case 0: case 5: case 6: vol += v; break;
                case 2: pitch += v; break;
                case 3: lpf += v; break;
            }
        }
    }
}
