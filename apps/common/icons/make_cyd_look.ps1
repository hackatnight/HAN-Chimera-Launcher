# Emulator home tiles in the menus' "H@N Night" look (lx_ui_style.c theme 0): header-gradient navy, accent glow,
# bronze underline, a few header sparkles. A pass over the tiles the other scripts made (make_system_icons.ps1 on
# the photos, make_nds_icon.ps1, make_psx_icon.ps1): their old navy background is rebuilt exactly, swapped for the
# new one; the object's shadow (old background darkened) is carried over, the object itself is kept.
#   powershell -File make_cyd_look.ps1            (in place: the 16 photo tiles here, hn_nds/hn_psx/hn_vb icons; then
#                                                  copies each photo tile to the hn_* app that uses it)
# Run it once on freshly made tiles: a second pass finds no old background and leaves the tile as it is.
param([string]$Dir = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class CydLook {
    const int S = 88;
    static int[] Read(Bitmap b) {
        var r = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        var px = new int[b.Width * b.Height]; Marshal.Copy(r.Scan0, px, 0, px.Length); b.UnlockBits(r); return px;
    }
    static Bitmap Write(int[] px, int w, int h) {
        var b = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        var r = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        Marshal.Copy(px, 0, r.Scan0, px.Length); b.UnlockBits(r); return b;
    }
    static Color C(int a, int rgb) { return Color.FromArgb(a, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }

    // the old background: photo tiles drew it at 88 px; the drawn DS/PS1 tiles at 4x, then scaled down
    static int[] OldBg(bool drawn) {
        int k = drawn ? 4 : 1, s = S * k;
        using (var b = new Bitmap(s, s, PixelFormat.Format32bppArgb)) {
            using (var g = Graphics.FromImage(b)) {
                if (drawn) g.SmoothingMode = SmoothingMode.AntiAlias;
                else { g.SmoothingMode = SmoothingMode.HighQuality; g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality; }
                using (var bg = new LinearGradientBrush(new Rectangle(0, 0, s, s), Color.FromArgb(255, 44, 58, 92), Color.FromArgb(255, 16, 22, 40), 90f))
                    g.FillRectangle(bg, 0, 0, s, s);
                using (var p = new GraphicsPath()) {
                    if (drawn) p.AddEllipse(-40, -60, s + 80, s); else p.AddEllipse(-10, -4, S + 20, S + 4);
                    using (var pg = new PathGradientBrush(p)) {
                        pg.CenterColor = Color.FromArgb(70, 140, 170, 230);
                        pg.SurroundColors = new[] { Color.FromArgb(0, 140, 170, 230) };
                        g.FillPath(pg, p);
                    }
                }
            }
            if (!drawn) return Read(b);
            using (var o = new Bitmap(S, S, PixelFormat.Format32bppArgb)) {
                using (var h = Graphics.FromImage(o)) {
                    h.InterpolationMode = InterpolationMode.HighQualityBicubic; h.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    h.DrawImage(b, 0, 0, S, S);
                }
                return Read(o);
            }
        }
    }

    // the new one: hdr_b -> bg gradient, accent glow behind the object
    static int[] NewBg() {
        using (var b = new Bitmap(S, S, PixelFormat.Format32bppArgb)) {
            using (var g = Graphics.FromImage(b)) {
                g.SmoothingMode = SmoothingMode.HighQuality; g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                using (var bg = new LinearGradientBrush(new Rectangle(0, 0, S, S), C(255, 0x2A3A4E), C(255, 0x0E1622), 90f))
                    g.FillRectangle(bg, 0, 0, S, S);
                using (var p = new GraphicsPath()) {
                    p.AddEllipse(-6, 4, S + 12, S - 4);
                    using (var pg = new PathGradientBrush(p)) {
                        pg.CenterColor = C(64, 0x86A8C4);
                        pg.SurroundColors = new[] { C(0, 0x86A8C4) };
                        g.FillPath(pg, p);
                    }
                }
            }
            return Read(b);
        }
    }

    // 4-point header sparkle at (x, y), arm length r, drawn only over background pixels
    static void Sparkle(int[] px, bool[] bgm, double x, double y, double r, int alpha) {
        for (int yy = (int)(y - r - 1); yy <= (int)(y + r + 1); yy++)
            for (int xx = (int)(x - r - 1); xx <= (int)(x + r + 1); xx++) {
                if (xx < 0 || yy < 0 || xx >= S || yy >= S || !bgm[yy * S + xx]) continue;
                double dx = Math.Abs(xx - x), dy = Math.Abs(yy - y);
                double arm = Math.Max(Math.Max(0, 1 - dx / r) * Math.Max(0, 1 - dy / 0.9), Math.Max(0, 1 - dy / r) * Math.Max(0, 1 - dx / 0.9));
                double core = Math.Max(0, 1 - Math.Sqrt(dx * dx + dy * dy) / 1.3);
                double a = Math.Min(1, Math.Max(arm, core)) * alpha / 255.0;
                if (a <= 0) continue;
                int i = yy * S + xx, c = px[i];
                int rr = (int)(((c >> 16) & 255) * (1 - a) + 255 * a), gg = (int)(((c >> 8) & 255) * (1 - a) + 255 * a), bb = (int)((c & 255) * (1 - a) + 255 * a);
                px[i] = unchecked((int)0xFF000000) | (rr << 16) | (gg << 8) | bb;
            }
    }

    public static string Restyle(string path, bool drawn) {
        int[] px;
        using (var raw = new Bitmap(path)) {
            if (raw.Width != S || raw.Height != S) return "skipped (not 88x88)";
            using (var b = new Bitmap(raw)) px = Read(b);
        }
        int[] ob = OldBg(drawn), nb = NewBg();
        var bgm = new bool[S * S];
        int nbg = 0, nsh = 0;
        for (int i = 0; i < px.Length; i++) {
            int p = px[i], o = ob[i], n = nb[i];
            int[] pc = { (p >> 16) & 255, (p >> 8) & 255, p & 255 }, oc = { (o >> 16) & 255, (o >> 8) & 255, o & 255 }, nc = { (n >> 16) & 255, (n >> 8) & 255, n & 255 };
            int d = Math.Max(Math.Abs(pc[0] - oc[0]), Math.Max(Math.Abs(pc[1] - oc[1]), Math.Abs(pc[2] - oc[2])));
            if (d <= 2) { px[i] = n; bgm[i] = true; nbg++; continue; }
            // shadow: the old background darkened evenly (same ratio on all three channels)
            double r0 = (pc[0] + 0.5) / (oc[0] + 0.5), r1 = (pc[1] + 0.5) / (oc[1] + 0.5), r2 = (pc[2] + 0.5) / (oc[2] + 0.5);
            double lo = Math.Min(r0, Math.Min(r1, r2)), hi = Math.Max(r0, Math.Max(r1, r2));
            if (hi <= 1.02 && hi - lo < 0.08) {
                double k = (r0 + r1 + r2) / 3;
                px[i] = unchecked((int)0xFF000000) | ((int)(nc[0] * k) << 16) | ((int)(nc[1] * k) << 8) | (int)(nc[2] * k);
                bgm[i] = k > 0.85; nsh++;
            }
        }
        if (nbg < 600) return "skipped (no old background found: already restyled?)";
        // top edge light (hdr_top) and the bronze underline, over background only
        for (int x = 0; x < S; x++) {
            int t = x;
            if (bgm[t]) { int c = px[t]; px[t] = Blend(c, 0xC8D6E2, 0.35); }
            for (int y = S - 3; y < S - 1; y++) { int i = y * S + x; if (bgm[i] || y == S - 2) px[i] = Blend(px[i], 0x9A8462, y == S - 2 ? 0.85 : 0.45); }
        }
        Sparkle(px, bgm, 74.5, 9.5, 4.2, 230);
        Sparkle(px, bgm, 81.5, 17.5, 2.6, 170);
        Sparkle(px, bgm, 11.5, 12.5, 2.4, 120);
        using (var o = Write(px, S, S)) o.Save(path, ImageFormat.Png);
        return string.Format("ok ({0} background, {1} shadow px)", nbg, nsh);
    }
    static int Blend(int c, int rgb, double a) {
        int r = (int)(((c >> 16) & 255) * (1 - a) + ((rgb >> 16) & 255) * a), g = (int)(((c >> 8) & 255) * (1 - a) + ((rgb >> 8) & 255) * a), b = (int)((c & 255) * (1 - a) + (rgb & 255) * a);
        return unchecked((int)0xFF000000) | (r << 16) | (g << 8) | b;
    }
}
'@
$apps = Resolve-Path (Join-Path $Dir '..\..')
$photo = 'a26','a78','a800','col','gb','gbc','gba','genesis','gg','lynx','neogeo','nes','pce','sms','snes','spectrum'
$use = @{ a26 = 'hn_a26\icon.png'; a78 = 'hn_a78\icon.png'; a800 = 'hn_a800\icon.png'; col = 'hn_sms\icons\hn_col\icon.png'
          gb = 'hn_gb\icons\hn_gb\icon.png'; gbc = 'hn_gb\icons\hn_gbc\icon.png'; gba = 'hn_gba\icon.png'; genesis = 'hn_genesis\icon.png'
          gg = 'hn_sms\icons\hn_gg\icon.png'; lynx = 'hn_lynx\icon.png'; neogeo = 'hn_neogeo\icon.png'; nes = 'hn_nes\icon.png'
          pce = 'hn_pce\icon.png'; sms = 'hn_sms\icons\hn_sms\icon.png'; snes = 'hn_snes\icon.png'; spectrum = 'hn_zx\icon.png' }
foreach ($n in $photo) {
    $p = Join-Path $Dir "$n.png"
    "{0,-9} {1}" -f $n, [CydLook]::Restyle($p, $false)
    if ($use[$n]) { Copy-Item -LiteralPath $p -Destination (Join-Path $apps $use[$n]) -Force }
}
foreach ($n in 'hn_nds','hn_psx','hn_vb') { "{0,-9} {1}" -f $n, [CydLook]::Restyle((Join-Path $apps "$n\icon.png"), $true) }
