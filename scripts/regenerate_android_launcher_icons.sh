#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
android_source_png="${repo_root}/src/assets/androidIcon.png"
android_res="${repo_root}/android/res"
debug_dir="${repo_root}/build/icon-debug"

if [[ ! -f "${android_source_png}" ]]; then
  echo "Missing Android source icon: ${android_source_png}" >&2
  exit 1
fi

if ! command -v magick >/dev/null 2>&1; then
  echo "Missing ImageMagick (need 'magick' on PATH)" >&2
  exit 1
fi

declare -a legacy_specs=(
  "mdpi 48"
  "hdpi 72"
  "xhdpi 96"
  "xxhdpi 144"
  "xxxhdpi 192"
)

declare -a adaptive_specs=(
  "mdpi 108"
  "hdpi 162"
  "xhdpi 216"
  "xxhdpi 324"
  "xxxhdpi 432"
)

debug_enabled="${ZINC_ANDROID_ICON_DEBUG:-0}"

safe_zone_label="66dp-of-108dp"

render_legacy_icon() {
  local px="$1"
  local out_path="$2"
  local inner_px

  inner_px=$(( px * 42 / 48 ))

  magick "${android_source_png}" \
    -background white \
    -gravity center \
    -resize "${inner_px}x${inner_px}" \
    -filter Lanczos \
    -define filter:blur=0.98 \
    -extent "${px}x${px}" \
    "${out_path}"
}

render_adaptive_foreground() {
  local canvas_px="$1"
  local out_path="$2"
  local inner_px

  magick "${android_source_png}" \
    -background none \
    -gravity center \
    -resize "${canvas_px}x${canvas_px}" \
    -filter Lanczos \
    -define filter:blur=0.98 \
    -extent "${canvas_px}x${canvas_px}" \
    "${out_path}"
}

render_debug_previews() {
  local canvas_px="$1"
  local foreground_path="$2"
  local density="$3"
  local density_dir="${debug_dir}/${density}"
  local safe_px=$(( canvas_px * 11 / 18 ))
  local inset_px=$(( (canvas_px - safe_px) / 2 ))

  mkdir -p "${density_dir}"

  magick "${foreground_path}" \
    -background white \
    -alpha remove \
    -alpha off \
    "${density_dir}/foreground-on-white.png"

  magick -size "${canvas_px}x${canvas_px}" xc:white \
    -stroke '#d32f2f' -strokewidth 2 -fill none \
    -draw "rectangle 1,1 $((canvas_px - 2)),$((canvas_px - 2))" \
    -stroke '#1976d2' -strokewidth 2 \
    -draw "rectangle ${inset_px},${inset_px} $((canvas_px - inset_px - 1)),$((canvas_px - inset_px - 1))" \
    "${density_dir}/guides.png"

  magick "${density_dir}/foreground-on-white.png" "${density_dir}/guides.png" \
    -compose over -composite \
    "${density_dir}/foreground-with-guides.png"

  magick -size "${canvas_px}x${canvas_px}" xc:black \
    -fill white \
    -draw "circle $((canvas_px / 2)),$((canvas_px / 2)) $((canvas_px / 2)),$((canvas_px - 1))" \
    "${density_dir}/mask-circle.png"

  magick "${density_dir}/foreground-on-white.png" "${density_dir}/mask-circle.png" \
    -compose copyopacity -composite \
    -background white -alpha remove \
    -alpha off \
    "${density_dir}/preview-circle.png"

  cat <<EOF > "${density_dir}/README.txt"
Foreground diagnostic assets for ${density} (${canvas_px}x${canvas_px}).

- foreground-on-white.png: exact adaptive foreground rendered on white
- guides.png: red outer canvas, blue ${safe_zone_label} safe zone
- foreground-with-guides.png: foreground plus guides
- preview-circle.png: simple circular mask preview

If the logo still looks cropped on-device while foreground-with-guides.png shows it inside the blue box,
the issue is outside this generator: APK packaging, launcher cache, or device-specific rendering.
EOF
}

for spec in "${legacy_specs[@]}"; do
  read -r density px <<<"${spec}"
  out_dir="${android_res}/mipmap-${density}"
  mkdir -p "${out_dir}"

  render_legacy_icon "${px}" "${out_dir}/ic_launcher.png"
  cp "${out_dir}/ic_launcher.png" "${out_dir}/ic_launcher_round.png"
done

for spec in "${adaptive_specs[@]}"; do
  read -r density px <<<"${spec}"
  out_dir="${android_res}/drawable-${density}"
  mkdir -p "${out_dir}"

  render_adaptive_foreground "${px}" "${out_dir}/ic_launcher_foreground.png"

  if [[ "${debug_enabled}" == "1" ]]; then
    render_debug_previews "${px}" "${out_dir}/ic_launcher_foreground.png" "${density}"
  fi
done

echo "Regenerated Android launcher icons under:"
echo "  ${android_res}/mipmap-*/ic_launcher*.png"
echo "  ${android_res}/drawable-*/ic_launcher_foreground.png"

if [[ "${debug_enabled}" == "1" ]]; then
  echo "Android icon diagnostics written to:"
  echo "  ${debug_dir}/"
fi
