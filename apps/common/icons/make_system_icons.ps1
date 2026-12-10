# Home screen tiles for the emulator apps: 88x88 PNGs (the launcher's ICON size; it rounds the corners) from
# the photos listed in system_icons.txt (Wikimedia Commons, public domain / CC0 / CC BY-SA: see CREDITS.txt).
#   powershell -File make_system_icons.ps1 -Src <folder with the downloaded photos> [-Out <folder>]
# Per photo: background removed when it is a JPEG on white (flood fill from the edges), only the largest
# object kept, cropped to the console where a cable ties the controller on (crop = x0 y0 x1 y1 of the object), scaled down in halving steps (no aliasing), lightly
# sharpened, soft shadow, on a dark navy gradient that matches the home screen. Windows' System.Drawing only.
param([Parameter(Mandatory)][string]$Src, [string]$Out = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class IconMaker {
    const int S = 88;

    static int[] Read(Bitmap b) {
        var r = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        var px = new int[b.Width * b.Height];
        Marshal.Copy(r.Scan0, px, 0, px.Length);
        b.UnlockBits(r);
        return px;
    }
    static Bitmap Write(int[] px, int w, int h) {
        var b = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        var r = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        Marshal.Copy(px, 0, r.Scan0, px.Length);
        b.UnlockBits(r);
        return b;
    }
    static Bitmap Scale(Bitmap src, int w, int h) {
        var d = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(d)) {
            g.CompositingMode = CompositingMode.SourceCopy;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            using (var ia = new ImageAttributes()) {
                ia.SetWrapMode(WrapMode.TileFlipXY);          // no dark fringe from outside the edges
                g.DrawImage(src, new Rectangle(0, 0, w, h), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, ia);
            }
        }
        return d;
    }

    // White studio background -> transparent: flood fill from the border over near-white pixels,
    // then a 1-pixel soft edge so the cut-out isn't jagged.
    static void KeyWhite(int[] px, int w, int h) {
        var bg = new bool[w * h];
        var q = new Queue<int>();
        Func<int, bool> white = i => { int c = px[i]; int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                                       return r > 228 && g > 228 && b > 228 && Math.Max(r, Math.Max(g, b)) - Math.Min(r, Math.Min(g, b)) < 18; };
        for (int x = 0; x < w; x++) { q.Enqueue(x); q.Enqueue((h - 1) * w + x); }
        for (int y = 0; y < h; y++) { q.Enqueue(y * w); q.Enqueue(y * w + w - 1); }
        while (q.Count > 0) {
            int i = q.Dequeue();
            if (bg[i] || !white(i)) continue;
            bg[i] = true;
            int x = i % w, y = i / w;
            if (x > 0) q.Enqueue(i - 1); if (x < w - 1) q.Enqueue(i + 1);
            if (y > 0) q.Enqueue(i - w); if (y < h - 1) q.Enqueue(i + w);
        }
        for (int i = 0; i < px.Length; i++) {
            if (bg[i]) { px[i] = 0; continue; }
            int x = i % w, y = i / w, n = 0;
            if (x > 0 && bg[i - 1]) n++; if (x < w - 1 && bg[i + 1]) n++;
            if (y > 0 && bg[i - w]) n++; if (y < h - 1 && bg[i + w]) n++;
            if (n > 0) px[i] = (px[i] & 0xFFFFFF) | ((255 - n * 50) << 24);
        }
    }

    // Keep the largest opaque object (alpha > 40, 8-connected); returns its bounding box.
    static Rectangle Largest(int[] px, int w, int h) {
        var lab = new int[w * h];
        int best = 0, bestN = 0, id = 0;
        var boxes = new List<Rectangle>();
        var st = new Stack<int>();
        for (int s = 0; s < px.Length; s++) {
            if (lab[s] != 0 || ((px[s] >> 24) & 255) <= 40) continue;
            id++;
            int n = 0, x0 = w, y0 = h, x1 = 0, y1 = 0;
            st.Push(s); lab[s] = id;
            while (st.Count > 0) {
                int i = st.Pop(); n++;
                int x = i % w, y = i / w;
                x0 = Math.Min(x0, x); x1 = Math.Max(x1, x); y0 = Math.Min(y0, y); y1 = Math.Max(y1, y);
                for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    int j = ny * w + nx;
                    if (lab[j] == 0 && ((px[j] >> 24) & 255) > 40) { lab[j] = id; st.Push(j); }
                }
            }
            boxes.Add(Rectangle.FromLTRB(x0, y0, x1 + 1, y1 + 1));
            if (n > bestN) { bestN = n; best = id; }
        }
        // soft edge pixels (alpha <= 40) belong to the object they touch: keep those next to the winner
        for (int i = 0; i < px.Length; i++) {
            if (lab[i] == best) continue;
            if (lab[i] != 0) { px[i] = 0; continue; }
            int x = i % w, y = i / w; bool near = false;
            for (int dy = -1; dy <= 1 && !near; dy++) for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (nx >= 0 && ny >= 0 && nx < w && ny < h && lab[ny * w + nx] == best) { near = true; break; }
            }
            if (!near) px[i] = 0;
        }
        return boxes[best - 1];
    }

    // 3x3 unsharp mask on colour (alpha kept): halving + bicubic leave 88 px images a little soft
    static void Sharpen(int[] px, int w, int h, double amt) {
        var o = (int[])px.Clone();
        for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
            int i = y * w + x, a = (o[i] >> 24) & 255;
            if (a == 0) continue;
            int c = 0; int[] ch = new int[3];
            for (int k = 0; k < 3; k++) {
                int sh = 16 - 8 * k, sum = 0, cnt = 0;
                for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                    int j = i + dy * w + dx;
                    if (((o[j] >> 24) & 255) < 128) continue;
                    sum += (o[j] >> sh) & 255; cnt++;
                }
                int v = (o[i] >> sh) & 255;
                double blur = cnt > 0 ? (double)sum / cnt : v;
                ch[k] = Math.Max(0, Math.Min(255, (int)Math.Round(v + amt * (v - blur))));
            }
            c = (a << 24) | (ch[0] << 16) | (ch[1] << 8) | ch[2];
            px[i] = c;
        }
    }

    public static void Make(string inPath, string outPath, double fill, double cx0, double cy0, double cx1, double cy1) {
        using (var raw = new Bitmap(inPath)) {
            // work copy ~640 px on the long side
            double k = 640.0 / Math.Max(raw.Width, raw.Height);
            var work = k < 1 ? Scale(raw, (int)(raw.Width * k), (int)(raw.Height * k)) : new Bitmap(raw);
            int w = work.Width, h = work.Height;
            var px = Read(work);
            work.Dispose();
            int c0 = px[0];                                   // opaque near-white corner: a studio background
            if (((c0 >> 24) & 255) > 200 && ((c0 >> 16) & 255) > 228 && ((c0 >> 8) & 255) > 228 && (c0 & 255) > 228)
                KeyWhite(px, w, h);
            Rectangle box = Largest(px, w, h);
            if (cx0 > 0 || cy0 > 0 || cx1 < 1 || cy1 < 1) {     // the console alone: its cable ties the controller on
                box = Rectangle.FromLTRB(box.X + (int)(box.Width * cx0), box.Y + (int)(box.Height * cy0),
                                         box.X + (int)(box.Width * cx1), box.Y + (int)(box.Height * cy1));
                for (int i = 0; i < px.Length; i++) if (!box.Contains(i % w, i / w)) px[i] = 0;
                box = Largest(px, w, h);                       // the cable stub cut off from the console goes too
            }
            using (var full = Write(px, w, h))
            using (var obj = full.Clone(box, PixelFormat.Format32bppArgb)) {
                // fit: the long side fills `fill` of the tile, short objects get no more than 64 px tall
                double maxW = S * fill, maxH = Math.Min(S * fill, 72);
                double f = Math.Min(maxW / obj.Width, maxH / obj.Height);
                int tw = Math.Max(1, (int)Math.Round(obj.Width * f)), th = Math.Max(1, (int)Math.Round(obj.Height * f));
                Bitmap cur = new Bitmap(obj);                     // halving steps down to <= 2x the target
                while (cur.Width / 2 >= tw * 2 && cur.Height / 2 >= th * 2) {
                    var nb = Scale(cur, cur.Width / 2, cur.Height / 2); cur.Dispose(); cur = nb;
                }
                var small = Scale(cur, tw, th); cur.Dispose();
                var sp = Read(small);
                Sharpen(sp, tw, th, 0.6);
                small.Dispose();
                small = Write(sp, tw, th);

                using (var tile = new Bitmap(S, S, PixelFormat.Format32bppArgb))
                using (var g = Graphics.FromImage(tile)) {
                    g.SmoothingMode = SmoothingMode.HighQuality;
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    using (var bgb = new LinearGradientBrush(new Rectangle(0, 0, S, S), Color.FromArgb(255, 44, 58, 92),
                                                             Color.FromArgb(255, 16, 22, 40), 90f))
                        g.FillRectangle(bgb, 0, 0, S, S);
                    using (var path = new GraphicsPath()) {           // soft light behind the object
                        path.AddEllipse(-10, -4, S + 20, S + 4);
                        using (var pg = new PathGradientBrush(path)) {
                            pg.CenterColor = Color.FromArgb(70, 140, 170, 230);
                            pg.SurroundColors = new[] { Color.FromArgb(0, 140, 170, 230) };
                            g.FillPath(pg, path);
                        }
                    }
                    int ox = (S - tw) / 2, oy = (S - th) / 2 + 2;
                    var shadow = new int[tw * th];                     // shadow: the object's alpha, blurred, below it
                    for (int i = 0; i < sp.Length; i++) shadow[i] = (((sp[i] >> 24) & 255) * 110 / 255) << 24;
                    using (var sb = Write(shadow, tw, th))
                    using (var blurred = Scale(Scale(sb, Math.Max(1, tw / 3), Math.Max(1, th / 3)), tw + 4, th + 4))
                        g.DrawImage(blurred, ox - 2, oy + 1);
                    g.DrawImage(small, ox, oy, tw, th);
                    tile.Save(outPath, ImageFormat.Png);
                }
                small.Dispose();
            }
        }
    }
}
'@
$list = Import-Csv -Path (Join-Path $PSScriptRoot 'system_icons.txt') -Delimiter "`t"
foreach ($e in $list) {
    $in = Join-Path $Src $e.file
    if (-not (Test-Path -LiteralPath $in)) { Write-Host "missing: $($e.file)"; continue }
    $o = Join-Path $Out ($e.icon + '.png')
    $c = if ($e.crop) { $e.crop -split ' ' | ForEach-Object { [double]$_ } } else { 0, 0, 1, 1 }
    [IconMaker]::Make($in, $o, [double]$e.fill, $c[0], $c[1], $c[2], $c[3])
    Write-Host "$($e.icon).png <- $($e.file)"
}
