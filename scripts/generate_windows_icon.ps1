param(
    [Parameter(Mandatory = $true)]
    [string]$InputPng,

    [Parameter(Mandatory = $true)]
    [string]$OutputIco
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Get-PngDimensions {
    param(
        [Parameter(Mandatory = $true)]
        [byte[]]$Bytes
    )

    if ($Bytes.Length -lt 24) {
        throw "PNG file is too small to contain a valid IHDR chunk."
    }

    $pngSignature = [byte[]](137, 80, 78, 71, 13, 10, 26, 10)
    for ($index = 0; $index -lt $pngSignature.Length; $index++) {
        if ($Bytes[$index] -ne $pngSignature[$index]) {
            throw "Input file is not a valid PNG."
        }
    }

    $ihdr = [System.Text.Encoding]::ASCII.GetString($Bytes, 12, 4)
    if ($ihdr -ne "IHDR") {
        throw "PNG does not contain an IHDR chunk at the expected offset."
    }

    $readUInt32BigEndian = {
        param([int]$Offset)

        [uint32](
            (($Bytes[$Offset] -band 0xFF) -shl 24) -bor
            (($Bytes[$Offset + 1] -band 0xFF) -shl 16) -bor
            (($Bytes[$Offset + 2] -band 0xFF) -shl 8) -bor
            ($Bytes[$Offset + 3] -band 0xFF)
        )
    }

    @{
        Width = [int](& $readUInt32BigEndian 16)
        Height = [int](& $readUInt32BigEndian 20)
    }
}

function New-IcoBytes {
    param(
        [Parameter(Mandatory = $true)]
        [byte[]]$PngBytes,

        [Parameter(Mandatory = $true)]
        [int]$Width,

        [Parameter(Mandatory = $true)]
        [int]$Height
    )

    if ($Width -le 0 -or $Height -le 0) {
        throw "PNG dimensions must be positive."
    }

    if ($Width -gt 256 -or $Height -gt 256) {
        throw "Windows ICO entries support up to 256x256 pixels. Got ${Width}x${Height}."
    }

    $iconBytes = New-Object byte[] (6 + 16 + $PngBytes.Length)
    $script:offset = 0

    $writeUInt16 = {
        param([UInt16]$Value)

        $iconBytes[$offset] = [byte]($Value -band 0xFF)
        $iconBytes[$offset + 1] = [byte](($Value -shr 8) -band 0xFF)
        $script:offset += 2
    }

    $writeUInt32 = {
        param([UInt32]$Value)

        $iconBytes[$offset] = [byte]($Value -band 0xFF)
        $iconBytes[$offset + 1] = [byte](($Value -shr 8) -band 0xFF)
        $iconBytes[$offset + 2] = [byte](($Value -shr 16) -band 0xFF)
        $iconBytes[$offset + 3] = [byte](($Value -shr 24) -band 0xFF)
        $script:offset += 4
    }

    & $writeUInt16 0
    & $writeUInt16 1
    & $writeUInt16 1

    $encodedWidth = if ($Width -eq 256) { 0 } else { $Width }
    $encodedHeight = if ($Height -eq 256) { 0 } else { $Height }
    $iconBytes[$offset] = [byte]$encodedWidth
    $iconBytes[$offset + 1] = [byte]$encodedHeight
    $iconBytes[$offset + 2] = 0
    $iconBytes[$offset + 3] = 0
    $script:offset += 4

    & $writeUInt16 1
    & $writeUInt16 32
    & $writeUInt32 ([uint32]$PngBytes.Length)
    & $writeUInt32 22

    [Array]::Copy($PngBytes, 0, $iconBytes, $offset, $PngBytes.Length)
    $iconBytes
}

function Convert-ToPngBytes {
    param(
        [Parameter(Mandatory = $true)]
        [string]$InputPath,

        [Parameter(Mandatory = $true)]
        [int]$TargetSize
    )

    Add-Type -AssemblyName System.Drawing

    $sourceImage = [System.Drawing.Image]::FromFile($InputPath)
    try {
        $bitmap = New-Object System.Drawing.Bitmap $TargetSize, $TargetSize
        try {
            $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.Clear([System.Drawing.Color]::Transparent)
                $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
                $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
                $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
                $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
                $graphics.DrawImage($sourceImage, 0, 0, $TargetSize, $TargetSize)

                $stream = New-Object System.IO.MemoryStream
                try {
                    $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
                    $stream.ToArray()
                }
                finally {
                    $stream.Dispose()
                }
            }
            finally {
                $graphics.Dispose()
            }
        }
        finally {
            $bitmap.Dispose()
        }
    }
    finally {
        $sourceImage.Dispose()
    }
}

$resolvedInput = (Resolve-Path -LiteralPath $InputPng).Path
$resolvedOutput = if ([System.IO.Path]::IsPathRooted($OutputIco)) {
    $OutputIco
}
else {
    [System.IO.Path]::GetFullPath((Join-Path (Get-Location) $OutputIco))
}

$outputDirectory = Split-Path -Parent $resolvedOutput
if (-not [string]::IsNullOrWhiteSpace($outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null
}

$pngBytes = [System.IO.File]::ReadAllBytes($resolvedInput)
$dimensions = Get-PngDimensions -Bytes $pngBytes
$targetSize = [Math]::Min([Math]::Max($dimensions.Width, $dimensions.Height), 256)

if ($dimensions.Width -ne $targetSize -or $dimensions.Height -ne $targetSize) {
    $pngBytes = Convert-ToPngBytes -InputPath $resolvedInput -TargetSize $targetSize
}

$icoBytes = New-IcoBytes -PngBytes $pngBytes -Width $targetSize -Height $targetSize
[System.IO.File]::WriteAllBytes($resolvedOutput, $icoBytes)
