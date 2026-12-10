# hn_vb home tile: an original drawing (dark red-black visor headset on its stand, red picture, no logos) on the
# emulator icons' navy gradient; make_cyd_look.ps1 then restyles it like the other tiles.
#   powershell -File make_vb_icon.ps1 [-Out ..\..\hn_vb\icon.png]
# Drawn at 4x and scaled down (smooth edges). Windows' System.Drawing only.
param([string]$Out = (Join-Path $PSScriptRoot '..\..\hn_vb\icon.png'))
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
# stand: two legs from a neck under the visor
$leg = New-Object Drawing.Pen (C 255 46 46 52), 16; $leg.StartCap = 'Round'; $leg.EndCap = 'Round'
$sh = New-Object Drawing.Pen (C 90 0 0 0), 16; $sh.StartCap = 'Round'; $sh.EndCap = 'Round'
foreach ($p in @($sh, $leg)) { $d = if ($p -eq $sh) { 6 } else { 0 }
  $g.DrawLine($p, 176 + $d, 220 + $d, 110 + $d, 318 + $d); $g.DrawLine($p, 176 + $d, 220 + $d, 242 + $d, 318 + $d) }
$g.FillPath((New-Object Drawing.SolidBrush (C 255 52 52 58)), (RR 160 196 32 40 8))
# visor: shadow, black body with a red-maroon upper half, eye cups, red picture glow in each eye, top stripe
$g.FillPath((New-Object Drawing.SolidBrush (C 90 0 0 0)), (RR 30 96 300 120 44))
$body = RR 22 86 300 120 44
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 22, 86, 300, 120), (C 255 70 70 78), (C 255 24 24 28), 90), $body)
$g.DrawPath((New-Object Drawing.Pen (C 255 12 12 14), 4), $body)
$g.FillPath((New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 30, 90, 284, 40), (C 255 200 30 40), (C 255 120 10 20), 90), (RR 34 92 276 34 16))
foreach ($x in 70, 192) {
  $g.FillEllipse((New-Object Drawing.SolidBrush (C 255 10 10 12)), $x, 134, 84, 56)
  $eye = New-Object Drawing.Drawing2D.GraphicsPath; $eye.AddEllipse($x + 10, 142, 64, 40)
  $eg = New-Object Drawing.Drawing2D.PathGradientBrush $eye; $eg.CenterColor = (C 255 255 60 50); $eg.SurroundColors = @((C 255 90 0 8))
  $g.FillPath($eg, $eye)
  $g.DrawLine((New-Object Drawing.Pen (C 220 255 150 140), 3), $x + 24, 168, $x + 60, 154)
}
$g.FillRectangle((New-Object Drawing.SolidBrush (C 255 230 230 236)), 150, 102, 44, 8)
$g.Dispose()
$o = New-Object Drawing.Bitmap 88, 88
$h = [Drawing.Graphics]::FromImage($o); $h.InterpolationMode = 'HighQualityBicubic'; $h.PixelOffsetMode = 'HighQuality'
$h.DrawImage($b, 0, 0, 88, 88); $h.Dispose()
$o.Save([IO.Path]::GetFullPath($Out), [Drawing.Imaging.ImageFormat]::Png); $o.Dispose(); $b.Dispose()
[IO.Path]::GetFullPath($Out)
