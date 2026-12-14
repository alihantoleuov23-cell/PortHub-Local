// 3D positioning: distance attenuation from the bank's attenuation curves and stereo panning from the
// emitter's direction relative to the listener. Coordinates are the game's (Unity: x right, y up, z forward).
using System;

namespace PortHub.AkPlayer
{
    public struct Spatial
    {
        public bool Is3D;
        public float VolDb;        // distance attenuation
        public float Lpf;          // added low-pass (0..100)
        public float Pan;          // -1 left .. +1 right, already narrowed by spread
    }

    public sealed partial class Engine
    {
        /// <summary>Game object used as the listener; ulong.MaxValue means none (listener at the origin facing +z).</summary>
        public ulong Listener = ulong.MaxValue;

        public void SetListener(ulong go) { Enqueue(() => Listener = go); }

        public void SetPosition(ulong go, float x, float y, float z, float fx, float fy, float fz, float tx, float ty, float tz)
        {
            Enqueue(() =>
            {
                var g = Go(go); g.X = x; g.Y = y; g.Z = z;
                if (fx != 0 || fy != 0 || fz != 0) { g.FX = fx; g.FY = fy; g.FZ = fz; }
                if (tx != 0 || ty != 0 || tz != 0) { g.TX = tx; g.TY = ty; g.TZ = tz; }
            });
        }

        /// <summary>The node whose positioning settings apply: the nearest one that overrides its parent, else the top.</summary>
        Node PositioningNode(uint nodeId)
        {
            Node last = null;
            for (int guard = 0; nodeId != 0 && guard < 32; guard++)
            {
                var n = Get<Node>(nodeId); if (n == null) break;
                if (n.OverrideParentPositioning) return n;
                last = n; nodeId = n.ParentId;
            }
            return last;
        }

        public Spatial SpatialFor(uint nodeId, GameObj go)
        {
            var s = new Spatial();
            var pn = PositioningNode(nodeId);
            if (pn == null || !pn.Is3D) return s;
            s.Is3D = true;
            GameObj lis; gos.TryGetValue(Listener, out lis);
            float lx = 0, ly = 0, lz = 0, fx = 0, fy = 0, fz = 1, tx = 0, ty = 1, tz = 0;
            if (lis != null) { lx = lis.X; ly = lis.Y; lz = lis.Z; fx = lis.FX; fy = lis.FY; fz = lis.FZ; tx = lis.TX; ty = lis.TY; tz = lis.TZ; }
            float dx = go.X - lx, dy = go.Y - ly, dz = go.Z - lz;
            float dist = (float)Math.Sqrt(dx * dx + dy * dy + dz * dz);

            float spread = 0;
            var att = Get<AttenuationObj>(pn.AttenuationId);
            if (att != null)
            {
                var vc = att.CurveFor(0);
                if (vc != null)
                {
                    float y = Curve.Eval(vc, dist);
                    float gain = att.Scaling[att.Use[0]] == 2 ? 1 + y : (float)Math.Pow(10, y / 20);
                    s.VolDb = gain <= 0.0001f ? -200f : (float)(20 * Math.Log10(gain));
                }
                var lc = att.CurveFor(3); if (lc != null) s.Lpf = Curve.Eval(lc, dist);
                var sc = att.CurveFor(5); if (sc != null) spread = Math.Max(0, Math.Min(100, Curve.Eval(sc, dist))) / 100f;
            }

            // listener basis: right = top x front (left-handed, like the game)
            float rx = ty * fz - tz * fy, ry = tz * fx - tx * fz, rz = tx * fy - ty * fx;
            float rl = (float)Math.Sqrt(rx * rx + ry * ry + rz * rz), fl = (float)Math.Sqrt(fx * fx + fy * fy + fz * fz);
            if (dist > 1e-4f && rl > 1e-6f && fl > 1e-6f)
            {
                float side = (dx * rx + dy * ry + dz * rz) / rl / dist;   // sine of azimuth
                s.Pan = Math.Max(-1, Math.Min(1, side)) * (1 - spread);
            }
            return s;
        }
    }
}
