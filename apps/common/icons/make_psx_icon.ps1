# hn_psx home tile: an original drawing (grey disc console + pad, no logos) on the emulator icons' navy gradient.
#   powershell -File make_psx_icon.ps1 [-Out ..\..\hn_psx\icon.png]
# Drawn at 4x and scaled down (smooth edges). Windows' System.Drawing only.
param([string]$Out = (Join-Path $PSScriptRoot '..\..\hn_psx\icon.png'))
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
# shadow, console body, top step, disc lid, buttons
$g.FillPath((New-Object Drawing.SolidBrush (C 90 0 0 0)), (RR 34 122 290 132 26))
$body = RR 26 110 290 132 26
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 26, 110, 290, 132), (C 255 222 222 218), (C 255 168 168 166), 90), $body)
$g.DrawPath((New-Object Drawing.Pen (C 255 120 120 122), 3), $body)
$g.FillPath((New-Object Drawing.SolidBrush (C 255 150 150 152)), (RR 40 210 262 18 8))
$g.FillEllipse((New-Object Drawing.SolidBrush (C 255 188 188 186)), 70, 118, 116, 86)
$g.DrawEllipse((New-Object Drawing.Pen (C 255 130 130 134), 4), 70, 118, 116, 86)
$g.FillEllipse((New-Object Drawing.SolidBrush (C 255 150 150 154)), 116, 150, 24, 20)
foreach ($x in 214, 262) { $g.FillEllipse((New-Object Drawing.SolidBrush (C 255 140 140 146)), $x, 150, 30, 24); $g.DrawEllipse((New-Object Drawing.Pen (C 255 100 100 106), 3), $x, 150, 30, 24) }
$g.FillRectangle((New-Object Drawing.SolidBrush (C 255 40 200 90)), 230, 190, 10, 6)
# pad: grey body with two grips, d-pad, four coloured buttons
$pad = New-Object Drawing.Drawing2D.GraphicsPath
$pad.AddEllipse(96, 238, 70, 70); $pad.AddEllipse(206, 238, 70, 70); $pad.AddRectangle((New-Object Drawing.RectangleF 126, 238, 120, 46))
$g.TranslateTransform(4, 6); $g.FillPath((New-Object Drawing.SolidBrush (C 90 0 0 0)), $pad); $g.ResetTransform()
$g.FillRegion((New-Object Drawing.SolidBrush (C 255 196 196 194)), (New-Object Drawing.Region $pad))
$g.FillRectangle((New-Object Drawing.SolidBrush (C 255 70 70 76)), 120, 258, 26, 8); $g.FillRectangle((New-Object Drawing.SolidBrush (C 255 70 70 76)), 129, 249, 8, 26)
$cols = @((C 255 70 200 150), (C 255 230 80 90), (C 255 90 140 235), (C 255 225 120 200))
$pos = @(@(240, 246), @(252, 258), @(240, 270), @(228, 258))
for ($i = 0; $i -lt 4; $i++) { $g.FillEllipse((New-Object Drawing.SolidBrush $cols[$i]), $pos[$i][0], $pos[$i][1], 12, 12) }
$g.Dispose()
$o = New-Object Drawing.Bitmap 88, 88
$h = [Drawing.Graphics]::FromImage($o); $h.InterpolationMode = 'HighQualityBicubic'; $h.PixelOffsetMode = 'HighQuality'
$h.DrawImage($b, 0, 0, 88, 88); $h.Dispose()
$o.Save([IO.Path]::GetFullPath($Out), [Drawing.Imaging.ImageFormat]::Png); $o.Dispose(); $b.Dispose()
[IO.Path]::GetFullPath($Out)
