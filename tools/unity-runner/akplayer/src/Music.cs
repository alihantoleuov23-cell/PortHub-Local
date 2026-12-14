// Interactive music: switch containers choose a child from states/switches, playlist containers walk their
// item tree, segments start their track clips so the entry cue lands on the beat, and state changes move to
// the new child at the transition rule's sync point with its fades. Transition segments are not played yet.
using System;
using System.Collections.Generic;

namespace PortHub.AkPlayer
{
    sealed class PlaylistCursor
    {
        sealed class Frame { public PlaylistItem Item; public List<PlaylistItem> Order; public int Idx; public int Left; }
        readonly Stack<Frame> stack = new Stack<Frame>();
        readonly PlaylistItem root; readonly Random rnd; bool started;
        readonly Dictionary<PlaylistItem, int> stepPos = new Dictionary<PlaylistItem, int>();
        public PlaylistCursor(PlaylistItem r, Random random) { root = r; rnd = random; }

        Frame Push(PlaylistItem it)
        {
            var f = new Frame { Item = it, Left = it.Loop == 0 ? -1 : it.Loop };
            if (it.Children.Count > 0) f.Order = MakeOrder(it);
            stack.Push(f); return f;
        }

        List<PlaylistItem> MakeOrder(PlaylistItem it)
        {
            var c = it.Children; var o = new List<PlaylistItem>();
            switch (it.RsType)
            {
                case 1: { int p; stepPos.TryGetValue(it, out p); o.Add(c[p % c.Count]); stepPos[it] = p + 1; break; } // sequence step
                case 2: { var pool = new List<PlaylistItem>(c); while (pool.Count > 0) { var x = Weighted(pool); o.Add(x); pool.Remove(x); } break; } // random continuous
                case 3: o.Add(Weighted(c)); break;                                                                   // random step
                default: o.AddRange(c); break;                                                                       // sequence continuous
            }
            return o;
        }

        PlaylistItem Weighted(List<PlaylistItem> items)
        {
            double total = 0; foreach (var x in items) total += Math.Max(1, x.Weight);
            double r = rnd.NextDouble() * total;
            foreach (var x in items) { r -= Math.Max(1, x.Weight); if (r <= 0) return x; }
            return items[items.Count - 1];
        }

        public uint Next()
        {
            if (!started) { started = true; if (root != null) Push(root); }
            for (int guard = 0; guard < 10000 && stack.Count > 0; guard++)
            {
                var f = stack.Peek();
                if (f.Item.Children.Count == 0)
                {
                    if (f.Left != 0 && f.Item.SegmentId != 0) { if (f.Left > 0) f.Left--; return f.Item.SegmentId; }
                    stack.Pop(); continue;
                }
                if (f.Idx < f.Order.Count) { Push(f.Order[f.Idx++]); continue; }
                if (f.Left > 0) f.Left--;
                if (f.Left == 0) { stack.Pop(); continue; }
                f.Order = MakeOrder(f.Item); f.Idx = 0;
            }
            return 0;
        }
    }

    sealed class MusicCtx
    {
        public MusicNode Top; public Instance Inst; public Action Done;
        public readonly Dictionary<uint, uint> Choice = new Dictionary<uint, uint>();          // switch -> chosen child
        public readonly Dictionary<uint, PlaylistCursor> Cursors = new Dictionary<uint, PlaylistCursor>();
        public readonly Dictionary<uint, int> SeqTrackPos = new Dictionary<uint, int>();
        public readonly List<Voice> Voices = new List<Voice>();
        public MusicSegmentNode Seg; public long SegStart; public long NextAt; public Instance SegInst;
        public uint PendingSeg; public bool HavePending;
        public bool Stopped, Ending, Ended; public bool SingleSegmentDone;
    }

    public sealed partial class Engine
    {
        readonly List<MusicCtx> music = new List<MusicCtx>();

        void MusicPlay(MusicNode node, Instance inst, Action done, long at, int fadeInMs)
        {
            var ctx = new MusicCtx { Top = node, Inst = inst, Done = done };
            inst.Owner.Active++;
            music.Add(ctx);
            uint seg = NextSegment(ctx);
            // A switch with no match for the current state plays silence and keeps listening (music waits for a state).
            if (seg == 0) { if (ctx.Choice.Count == 0) EndMusic(ctx); return; }
            StartSegment(ctx, seg, Math.Max(at, Now) + Ms(Get<MusicSegmentNode>(seg) != null ? Get<MusicSegmentNode>(seg).EntryCue : 0), fadeInMs, false);
        }

        // Walks from the top node to the next segment to play, choosing switch children and advancing playlists.
        uint NextSegment(MusicCtx ctx) { return Resolve(ctx, ctx.Top.Id, 0); }

        uint Resolve(MusicCtx ctx, uint id, int depth)
        {
            if (depth > 16) return 0;
            object o; objs.TryGetValue(id, out o);
            if (o is MusicSegmentNode)
            {
                if (id == ctx.Top.Id) { if (ctx.SingleSegmentDone) return 0; ctx.SingleSegmentDone = true; }
                return id;
            }
            if (o is MusicSwitchNode)
            {
                var sw = (MusicSwitchNode)o;
                uint child = ChooseSwitchChild(ctx, sw);
                ctx.Choice[sw.Id] = child;
                return child == 0 ? 0 : Resolve(ctx, child, depth + 1);
            }
            if (o is MusicRanSeqNode)
            {
                var rs = (MusicRanSeqNode)o;
                PlaylistCursor cur;
                if (!ctx.Cursors.TryGetValue(rs.Id, out cur)) { cur = new PlaylistCursor(rs.Root, rnd); ctx.Cursors[rs.Id] = cur; }
                return cur.Next();
            }
            return 0;
        }

        uint ChooseSwitchChild(MusicCtx ctx, MusicSwitchNode sw)
        {
            if (sw.Tree == null || sw.Tree.Length == 0) return 0;
            int node = 0;
            for (int d = 0; d < sw.GroupIds.Length; d++)
            {
                var t = sw.Tree[node];
                uint val = sw.GroupTypes[d] == 1 ? StateOf(sw.GroupIds[d]) : SwitchOf(ctx.Inst.Go, sw.GroupIds[d], 0);
                int found = -1, any = -1;
                for (int k = t.ChildIndex; k < t.ChildIndex + t.ChildCount && k < sw.Tree.Length; k++)
                {
                    if (sw.Tree[k].Key == val) { found = k; break; }
                    if (sw.Tree[k].Key == 0 && any < 0) any = k;
                }
                node = found >= 0 ? found : any;
                if (node < 0) return 0;
            }
            return sw.Tree[node].AudioNode;
        }

        void StartSegment(MusicCtx ctx, uint segId, long entryTime, int fadeInMs, bool preEntry)
        {
            var seg = Get<MusicSegmentNode>(segId);
            if (seg == null) return;
            ctx.Seg = seg; ctx.SegStart = entryTime - Ms(seg.EntryCue); ctx.NextAt = ctx.SegStart + Ms(seg.ExitCue);
            ctx.SegInst = new Instance { NodeId = seg.Id, Parent = ctx.Inst, Owner = ctx.Inst.Owner, Go = ctx.Inst.Go };
            foreach (var tid in seg.Children)
            {
                var tr = Get<MusicTrackNode>(tid); if (tr == null) continue;
                int sub = 0;
                int nsub = Math.Max(1, (int)tr.NumSubTracks);
                if (tr.TrackType == 1) sub = rnd.Next(nsub);
                else if (tr.TrackType == 2) { int p; ctx.SeqTrackPos.TryGetValue(tr.Id, out p); sub = p % nsub; ctx.SeqTrackPos[tr.Id] = p + 1; }
                else if (tr.TrackType == 3 && tr.SwAssoc != null)
                {
                    uint val = tr.SwGroupType == 1 ? StateOf(tr.SwGroupId) : SwitchOf(ctx.Inst.Go, tr.SwGroupId, tr.SwDefault);
                    sub = Array.IndexOf(tr.SwAssoc, val); if (sub < 0) sub = Array.IndexOf(tr.SwAssoc, tr.SwDefault);
                    if (sub < 0) continue;
                }
                var trInst = new Instance { NodeId = tr.Id, Parent = ctx.SegInst, Owner = ctx.Inst.Owner, Go = ctx.Inst.Go };
                foreach (var clip in tr.Clips)
                {
                    if (tr.TrackType != 0 && clip.TrackId != sub) continue;
                    double clipStart = clip.PlayAt + clip.BeginTrim, clipEnd = clip.PlayAt + clip.SrcDuration + clip.EndTrim;
                    double from = preEntry ? clipStart : Math.Max(clipStart, seg.EntryCue);
                    if (from >= clipEnd) continue;
                    var src = Media.Open(clip.SourceId);
                    if (src == null) { Log("no music media " + clip.SourceId); continue; }
                    var v = new Voice(src, tr, trInst, this) { StartAt = ctx.SegStart + Ms(from) };
                    v.SeekSource((int)((from - clip.PlayAt) * src.Rate / 1000.0));
                    v.SourceEnd = (long)((clip.SrcDuration + clip.EndTrim) * src.Rate / 1000.0);
                    if (fadeInMs > 0) v.FadeIn(fadeInMs * Rate / 1000);
                    ctx.Inst.Owner.Active++;
                    voices.Add(v); ctx.Voices.Add(v);
                }
            }
            if ((ctx.Inst.Owner.Flags & CbMusicSyncEntry) != 0)
                At(entryTime, () => QueueCallback(new Callback { Type = CbMusicSyncEntry, PlayingId = ctx.Inst.Owner.Id, EventId = ctx.Inst.Owner.EventId, Go = ctx.Inst.Go.Id, Cookie = ctx.Inst.Owner.Cookie }));
            ctx.PendingSeg = NextSegment(ctx); ctx.HavePending = true;
        }

        void MusicUpdate()
        {
            for (int i = music.Count - 1; i >= 0; i--)
            {
                var ctx = music[i];
                ctx.Voices.RemoveAll(v => v.Finished);
                if (ctx.Stopped || ctx.Ending)
                {
                    if (ctx.Voices.Count == 0) EndMusic(ctx);
                    continue;
                }
                if (!ctx.HavePending) continue;
                var next = ctx.PendingSeg == 0 ? null : Get<MusicSegmentNode>(ctx.PendingSeg);
                long startAt = ctx.NextAt - (next != null ? Ms(next.EntryCue) : 0);
                if (Now + 2 * SubBlock < startAt) continue;
                if ((ctx.Inst.Owner.Flags & CbMusicSyncExit) != 0)
                    QueueCallback(new Callback { Type = CbMusicSyncExit, PlayingId = ctx.Inst.Owner.Id, EventId = ctx.Inst.Owner.EventId, Go = ctx.Inst.Go.Id, Cookie = ctx.Inst.Owner.Cookie });
                if (next == null) { ctx.Ending = true; ctx.HavePending = false; continue; }
                StartSegment(ctx, next.Id, ctx.NextAt, 0, true);
            }
        }

        void EndMusic(MusicCtx ctx)
        {
            if (ctx.Ended) return;
            ctx.Ended = true; music.Remove(ctx);
            ctx.Inst.Owner.Active--;
            var d = ctx.Done; ctx.Done = null; if (d != null) d();
            EndCheck(ctx.Inst.Owner);
        }

        void MusicOnGroupChanged(uint group)
        {
            foreach (var ctx in music.ToArray())
            {
                if (ctx.Stopped || ctx.Ending) continue;
                foreach (var kv in new List<KeyValuePair<uint, uint>>(ctx.Choice))
                {
                    var sw = Get<MusicSwitchNode>(kv.Key);
                    if (sw == null || Array.IndexOf(sw.GroupIds, group) < 0) continue;
                    uint now = ChooseSwitchChild(ctx, sw);
                    if (now != kv.Value) { Transition(ctx, sw, kv.Value, now); break; }
                }
            }
        }

        TransRule FindRule(MusicTransNode n, uint src, uint dst)
        {
            TransRule best = null; int bestScore = -1;
            foreach (var r in n.Rules)
            {
                bool s = Array.IndexOf(r.Src, (int)src) >= 0, sa = Array.IndexOf(r.Src, -1) >= 0;
                bool d = Array.IndexOf(r.Dst, (int)dst) >= 0, da = Array.IndexOf(r.Dst, -1) >= 0;
                if (!(s || sa) || !(d || da)) continue;
                int score = (s ? 2 : 0) + (d ? 1 : 0);
                if (score > bestScore) { best = r; bestScore = score; }
            }
            return best;
        }

        long SyncPoint(MusicCtx ctx, uint syncType)
        {
            var seg = ctx.Seg; if (seg == null) return Now;
            double tNow = (Now - ctx.SegStart) * 1000.0 / Rate;      // ms into the segment
            double tempo = seg.Tempo > 0 ? seg.Tempo : 120, beat = 60000.0 / tempo * (4.0 / Math.Max(1, (int)seg.BeatValue));
            double bar = beat * Math.Max(1, (int)seg.BeatsPerBar);
            Func<double, double, double> nextOf = (period, origin) => period <= 0 ? tNow : origin + Math.Ceiling((tNow - origin) / period) * period;
            double t;
            switch (syncType)
            {
                case 0: return Now;
                case 1: t = nextOf(seg.GridPeriod > 0 ? seg.GridPeriod : bar, seg.EntryCue + seg.GridOffset); break;
                case 2: t = nextOf(bar, seg.EntryCue); break;
                case 3: t = nextOf(beat, seg.EntryCue); break;
                case 4: case 5:
                    t = seg.ExitCue;
                    foreach (var m in seg.MarkerPos) if (m >= tNow && m < t) t = m;
                    break;
                default: t = seg.ExitCue; break;
            }
            long at = ctx.SegStart + Ms(t);
            return at < Now ? Now : at;
        }

        void Transition(MusicCtx ctx, MusicSwitchNode sw, uint from, uint to)
        {
            var rule = FindRule(sw, from, to);
            uint sync = rule != null ? rule.SyncType : 0;
            long t = SyncPoint(ctx, sync);
            int outMs = rule != null ? rule.SrcTime : 0, inMs = rule != null ? rule.DstTime : 0;
            long outAt = t + (rule != null ? Ms(rule.SrcFadeOffset) : 0);
            bool postExit = rule != null && rule.PlayPostExit != 0 && sync == 7;
            var old = new List<Voice>(ctx.Voices);
            if (!postExit)
                At(Math.Max(Now, outAt), () => { foreach (var v in old) v.Stop((int)Math.Max(Ms(Math.Max(outMs, 10)), 1)); });
            ctx.Choice[sw.Id] = to;
            ctx.Cursors.Clear(); ctx.HavePending = false; ctx.SingleSegmentDone = false;
            uint seg = NextSegment(ctx);
            if (seg == 0) { ctx.Seg = null; return; }   // switched to nothing: silent until the next change
            bool pre = rule != null && rule.PlayPreEntry != 0;
            long entry = t + (rule != null ? Ms(rule.DstFadeOffset) : 0);
            if (entry < Now) entry = Now;
            var segNode = Get<MusicSegmentNode>(seg);
            if (pre && segNode != null && entry - Ms(segNode.EntryCue) < Now) pre = false;
            // start the new segment once its first audible frame is close
            long first = pre && segNode != null ? entry - Ms(segNode.EntryCue) : entry;
            At(Math.Max(Now, first - 2 * SubBlock), () => { if (!ctx.Stopped) StartSegment(ctx, seg, entry, inMs, pre); });
            ctx.HavePending = false;
        }

        void MusicStop(uint? target, ulong? go, int fadeMs)
        {
            foreach (var ctx in music)
            {
                if (go.HasValue && ctx.Inst.Go.Id != go.Value) continue;
                if (target.HasValue && !ctx.Inst.Under(target.Value) && !ContainsNode(ctx, target.Value)) continue;
                ctx.Stopped = true;
                foreach (var v in ctx.Voices) v.Stop((int)Ms(fadeMs));
            }
        }

        bool ContainsNode(MusicCtx ctx, uint id)
        {
            if (ctx.Top.Id == id || ctx.Choice.ContainsKey(id) || ctx.Choice.ContainsValue(id)) return true;
            return ctx.Seg != null && ctx.Seg.Id == id;
        }

        void musicStopPlaying(uint pid, int fadeMs)
        {
            foreach (var ctx in music)
                if (ctx.Inst.Owner.Id == pid) { ctx.Stopped = true; foreach (var v in ctx.Voices) v.Stop((int)Ms(fadeMs)); }
        }
    }
}
