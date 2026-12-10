# hn_nds home tile: an original generic dual-screen clamshell (no logos or text) on the emulator icons' navy gradient.
#   powershell -File make_nds_icon.ps1 [-Out ..\..\hn_nds\icon.png]
# Drawn at 4x and scaled down (smooth edges). Windows' System.Drawing only.
param([string]$Out = (Join-Path $PSScriptRoot '..\..\hn_nds\icon.png'))
Add-Type -AssemblyName System.Drawing
$K = 4; $S = 88 * $K
$b = New-Object Drawing.Bitmap $S, $S
$g = [Drawing.Graphics]::FromImage($b); $g.SmoothingMode = 'AntiAlias'
function C($a, $r, $gg, $bb) { [Drawing.Color]::FromArgb($a, $r, $gg, $bb) }
function RR($x, $y, $w, $h, $r) {
  $p = New-Object Drawing.Drawing2D.GraphicsPath
  $p.AddArc($x, $y, 2 * $r, 2 * $r, 180, 90); $p.AddArc($x + $w - 2 * $r, $y, 2 * $r, 2 * $r, 270, 90)
  $p.AddArc($x + $w - 2 * $r, $y + $h - 2 * $r, 2 * $r, 2 * $r, 0, 90); $p.AddArc($x, $y + $h - 2 * $r, 2 * $r, 2 * $r, 90, 90)
  $p.CloseFigure(); $p
}
$bg = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 0, 0, $S, $S), (C 255 42 58 78), (C 255 14 22 34), 90
$g.FillRectangle($bg, 0, 0, $S, $S)
$glow = New-Object Drawing.Drawing2D.GraphicsPath; $glow.AddEllipse(-40, -60, $S + 80, $S)
$pg = New-Object Drawing.Drawing2D.PathGradientBrush $glow; $pg.CenterColor = (C 64 134 168 196); $pg.SurroundColors = @((C 0 134 168 196))
$g.FillPath($pg, $glow)
# shadows; darker upper shell and silver-grey lower shell
$g.FillPath((New-Object Drawing.SolidBrush (C 55 0 0 0)), (RR 68 44 224 128 16))
$g.FillPath((New-Object Drawing.SolidBrush (C 90 0 0 0)), (RR 44 190 272 136 20))
$upper = RR 64 38 224 128 16
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 64, 38, 224, 128), (C 255 184 188 196), (C 255 126 130 138), 90), $upper)
$g.DrawPath((New-Object Drawing.Pen (C 255 92 96 104), 3), $upper)
$lower = RR 40 184 272 136 20
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 40, 184, 272, 136), (C 255 228 230 232), (C 255 176 180 186), 90), $lower)
$g.DrawPath((New-Object Drawing.Pen (C 255 128 132 138), 3), $lower)
# upper screen, dark with a faint blue-teal glow
$g.FillPath((New-Object Drawing.SolidBrush (C 255 10 14 22)), (RR 88 58 176 88 10))
$scrU = RR 93 63 166 78 8
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 93, 63, 166, 78), (C 255 22 52 68), (C 255 7 12 18), 90), $scrU)
$g.DrawPath((New-Object Drawing.Pen (C 255 58 64 74), 2), $scrU)
$ug = New-Object Drawing.Drawing2D.GraphicsPath; $ug.AddEllipse(108, 70, 136, 62)
$upg = New-Object Drawing.Drawing2D.PathGradientBrush $ug; $upg.CenterColor = (C 85 70 200 220); $upg.SurroundColors = @((C 0 40 140 170))
$g.FillPath($upg, $ug)
$g.FillEllipse((New-Object Drawing.SolidBrush (C 18 210 240 255)), 112, 70, 62, 18)
# bottom screen, dark bezel and glass
$g.FillPath((New-Object Drawing.SolidBrush (C 255 70 74 82)), (RR 106 210 140 82 10))
$scrL = RR 112 216 128 70 7
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 112, 216, 128, 70), (C 255 20 38 50), (C 255 7 11 17), 90), $scrL)
$g.DrawPath((New-Object Drawing.Pen (C 255 48 54 64), 2), $scrL)
$g.FillEllipse((New-Object Drawing.SolidBrush (C 16 160 210 225)), 122, 224, 44, 14)
# small d-pad cross on the left, four round face buttons on the right
$g.FillPath((New-Object Drawing.SolidBrush (C 255 64 68 76)), (RR 54 244 40 12 4))
$g.FillPath((New-Object Drawing.SolidBrush (C 255 64 68 76)), (RR 68 230 12 40 4))
foreach ($xy in @(@(264, 220), @(282, 238), @(264, 256), @(246, 238))) {
  $g.FillEllipse((New-Object Drawing.SolidBrush (C 255 120 124 132)), $xy[0], $xy[1], 16, 16)
  $g.FillEllipse((New-Object Drawing.SolidBrush (C 45 255 255 255)), ($xy[0] + 4), ($xy[1] + 3), 6, 4)
  $g.DrawEllipse((New-Object Drawing.Pen (C 255 78 82 90), 2), $xy[0], $xy[1], 16, 16)
}
# thin hinge bar joining the two halves
$hinge = RR 92 164 168 22 10
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 92, 164, 168, 22), (C 255 206 208 212), (C 255 118 122 130), 90), $hinge)
$g.DrawPath((New-Object Drawing.Pen (C 255 82 86 94), 2), $hinge)
$g.FillRectangle((New-Object Drawing.SolidBrush (C 90 255 255 255)), 108, 169, 136, 3)
$g.Dispose()
$o = New-Object Drawing.Bitmap 88, 88
$h = [Drawing.Graphics]::FromImage($o); $h.InterpolationMode = 'HighQualityBicubic'; $h.PixelOffsetMode = 'HighQuality'
$h.DrawImage($b, 0, 0, 88, 88); $h.Dispose()
$o.Save([IO.Path]::GetFullPath($Out), [Drawing.Imaging.ImageFormat]::Png); $o.Dispose(); $b.Dispose()
[IO.Path]::GetFullPath($Out)
