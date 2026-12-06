# mkxp-z NX2: draws the NRO icon (256x256 JPEG) with .NET System.Drawing.
# Usage (Windows PowerShell): powershell -ExecutionPolicy Bypass -File make_icon.ps1 <out.jpg>
param([string]$Out = "icon.jpg")
Add-Type -AssemblyName System.Drawing
$S = 256
$bmp = New-Object System.Drawing.Bitmap $S, $S
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic

# Background: diagonal gradient, the selection screen's colours
$rect = New-Object System.Drawing.Rectangle 0, 0, $S, $S
$bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 20, 22, 60)), ([System.Drawing.Color]::FromArgb(255, 92, 48, 170)), 45
$g.FillRectangle($bg, $rect)
# Soft glow behind the title
$glow = New-Object System.Drawing.Drawing2D.GraphicsPath
$glow.AddEllipse(-20, 20, 296, 190)
$pg = New-Object System.Drawing.Drawing2D.PathGradientBrush $glow
$pg.CenterColor = [System.Drawing.Color]::FromArgb(110, 98, 128, 255)
$pg.SurroundColors = @([System.Drawing.Color]::FromArgb(0, 98, 128, 255))
$g.FillPath($pg, $glow)

function Font($names, $size, $style) {
    foreach ($n in $names) {
        $f = New-Object System.Drawing.Font $n, $size, $style, ([System.Drawing.GraphicsUnit]::Pixel)
        if ($f.Name -eq $n) { return $f }
    }
    return New-Object System.Drawing.Font "Arial", $size, $style, ([System.Drawing.GraphicsUnit]::Pixel)
}
$center = New-Object System.Drawing.StringFormat
$center.Alignment = [System.Drawing.StringAlignment]::Center
$center.LineAlignment = [System.Drawing.StringAlignment]::Center
$center.FormatFlags = [System.Drawing.StringFormatFlags]::NoWrap

# "mkxp-z"
$fSmall = Font @("Segoe UI Semibold", "Segoe UI") 34 ([System.Drawing.FontStyle]::Regular)
$g.DrawString("mkxp-z", $fSmall, (New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 200, 206, 255))), (New-Object System.Drawing.RectangleF 0, 22, $S, 44), $center)

# "NX2", with a shadow
$fBig = Font @("Segoe UI Black", "Arial Black", "Segoe UI") 84 ([System.Drawing.FontStyle]::Bold)
$g.DrawString("NX2", $fBig, (New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(120, 10, 8, 30))), (New-Object System.Drawing.RectangleF -36, 68, ($S + 80), 110), $center)
$g.DrawString("NX2", $fBig, [System.Drawing.Brushes]::White, (New-Object System.Drawing.RectangleF -40, 64, ($S + 80), 110), $center)

# An RPG dialogue box: dark panel, white rounded border, text dots and a cursor
$bx = 26; $by = 178; $bw = $S - 52; $bh = 54; $r = 10
$box = New-Object System.Drawing.Drawing2D.GraphicsPath
$box.AddArc($bx, $by, $r*2, $r*2, 180, 90)
$box.AddArc($bx + $bw - $r*2, $by, $r*2, $r*2, 270, 90)
$box.AddArc($bx + $bw - $r*2, $by + $bh - $r*2, $r*2, $r*2, 0, 90)
$box.AddArc($bx, $by + $bh - $r*2, $r*2, $r*2, 90, 90)
$box.CloseFigure()
$g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(215, 12, 14, 38))), $box)
$g.DrawPath((New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 235, 238, 255)), 4), $box)
$dot = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 235, 238, 255))
foreach ($i in 0..2) { $g.FillRectangle($dot, $bx + 22 + $i * 22, $by + 23, 10, 10) }
$tri = @((New-Object System.Drawing.Point ($bx + $bw - 34), ($by + 20)), (New-Object System.Drawing.Point ($bx + $bw - 18), ($by + 20)), (New-Object System.Drawing.Point ($bx + $bw - 26), ($by + 34)))
$g.FillPolygon((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 120, 150, 255))), $tri)

$g.Dispose()
$codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq "image/jpeg" }
$ep = New-Object System.Drawing.Imaging.EncoderParameters 1
$ep.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality), 95L
$bmp.Save($Out, $codec, $ep)
$bmp.Dispose()
Write-Output "icon written: $Out"
