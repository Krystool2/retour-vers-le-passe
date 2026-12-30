#!/bin/bash
# Upscales the films of a Cinematiques folder (originales -> upscalees) with Real-CUGAN. Usage: agrandir.sh <Cinematiques folder>
# a free tool made for animation, running on the GPU. It can be run again: films already done are kept.
export LC_ALL=C
FILMS="${1:?dossier Cinematiques}"
OUTIL="$(cd "$(dirname "$0")" && pwd)/realcugan"
fin() { echo; echo "$1"; exit "${2:-1}"; }
case "$(uname -s)" in Darwin) CUGAN_OS=macos ;; Linux) CUGAN_OS=ubuntu ;; *) CUGAN_OS=windows ;; esac
for b in /opt/homebrew/bin "$HOME/.homebrew/bin" "$HOME/homebrew/bin" /usr/local/bin; do
  [ -d "$b" ] && PATH="$PATH:$b"
done
if ! command -v ffmpeg > /dev/null; then
  [ "$CUGAN_OS" = windows ] && fin "ffmpeg est introuvable : relance Construire le jeu, il installe ffmpeg."
  command -v brew > /dev/null || fin "Homebrew est introuvable."
  echo "== Installation de ffmpeg (une seule fois)"
  brew install ffmpeg || fin "Homebrew n'a pas pu installer ffmpeg."
fi

# the tool, downloaded once (github.com/nihui/realcugan-ncnn-vulkan)
CUGAN=$(find "$OUTIL" \( -name realcugan-ncnn-vulkan -o -name realcugan-ncnn-vulkan.exe \) -type f 2> /dev/null | head -1)
if [ -z "$CUGAN" ]; then
  echo "== Telechargement de Real-CUGAN (une seule fois)"
  URL=$(curl -sL https://api.github.com/repos/nihui/realcugan-ncnn-vulkan/releases/latest | grep -o "https://[^\"]*${CUGAN_OS}\\.zip" | head -1)
  [ -n "$URL" ] || fin "Impossible de trouver Real-CUGAN sur GitHub (pas d'internet ?)."
  mkdir -p "$OUTIL" && curl -L --fail -o "$OUTIL/cugan.zip" "$URL" || fin "Le telechargement a echoue."
  # unzip, or on Windows the system's tar.exe, Python or PowerShell (scripts/fetch_lib.sh)
  here="$(cd "$(dirname "$0")/.." && pwd)"; . "$here/scripts/fetch_lib.sh"
  { fetch_unzip "$OUTIL" cugan.zip && rm "$OUTIL/cugan.zip"; } || fin "Le fichier telecharge est abime."
  CUGAN=$(find "$OUTIL" \( -name realcugan-ncnn-vulkan -o -name realcugan-ncnn-vulkan.exe \) -type f | head -1)
  [ -n "$CUGAN" ] || fin "Real-CUGAN est introuvable apres le telechargement."
  chmod +x "$CUGAN"
  xattr -dr com.apple.quarantine "$OUTIL" 2> /dev/null
fi
MODELS="$(dirname "$CUGAN")/models-se"

echo
echo "Agrandir combien de fois ?  2 = 1024x768 (conseille, environ 1 a 3 heures pour tout)   3 = 1536x1152   4 = 2048x1536 (bien plus long)"
read -r -p "Ton choix [2] : " S
case "$S" in 3|4) ;; *) S=2 ;; esac

SRC="$FILMS/originales" DST="$FILMS/upscalees" WORK="$FILMS/.travail"
mkdir -p "$DST"
ls "$SRC"/*.mp4 > /dev/null 2>&1 || fin "Aucune cinematique dans Cinematiques/originales : lance d'abord 'Extraire les cinematiques'."
total=$(ls "$SRC"/*.mp4 | wc -l | tr -d ' ')
n=0 faits=0 gardes=0 rates=0
for f in "$SRC"/*.mp4; do
  n=$((n + 1))
  nom=$(basename "$f" .mp4)
  # already upscaled (by this tool or another one: V19_topaz.mp4, V19_x4.mov ...): kept
  if ls "$DST" 2> /dev/null | grep -Eiq "^${nom}([^A-Za-z0-9].*)?\.(mp4|mov|mkv|m4v)$"; then gardes=$((gardes + 1)); continue; fi
  echo "[$n/$total] $nom : agrandissement x$S..."
  rm -rf "$WORK"; mkdir -p "$WORK/in" "$WORK/out" "$WORK/seg"
  fps=$(ffprobe -v error -select_streams v:0 -show_entries stream=avg_frame_rate -of csv=p=0 "$f")
  ffmpeg -nostdin -v error -i "$f" -fps_mode passthrough "$WORK/in/%06d.png" || { echo "    lecture impossible"; rates=$((rates + 1)); continue; }
  # in batches of 300 frames, so as not to fill the disk
  ok=1 k=0
  while ls "$WORK/in" | grep -q png; do
    k=$((k + 1)); mkdir -p "$WORK/b"
    ls "$WORK/in" | head -300 | while read -r p; do mv "$WORK/in/$p" "$WORK/b/"; done
    first=$(ls "$WORK/b" | head -1 | sed 's/\.png//')
    "$CUGAN" -i "$WORK/b" -o "$WORK/out" -s "$S" -n 0 -m "$MODELS" -f png > /dev/null 2>&1 || { ok=0; break; }
    ffmpeg -nostdin -v error -y -framerate "$fps" -start_number "$((10#$first))" -i "$WORK/out/%06d.png" \
      -c:v libx264 -preset veryfast -crf 17 -pix_fmt yuv420p "$WORK/seg/$(printf %04d $k).mp4" || { ok=0; break; }
    rm -rf "$WORK/b" "$WORK/out"; mkdir -p "$WORK/out"
  done
  if [ "$ok" = 1 ]; then
    for s in "$WORK"/seg/*.mp4; do echo "file '$s'"; done > "$WORK/liste.txt"
    ffmpeg -nostdin -v error -y -f concat -safe 0 -i "$WORK/liste.txt" -i "$f" -map 0:v -map 1:a? -c copy -movflags +faststart \
      "$DST/${nom}_cugan${S}x.mp4" || ok=0
  fi
  if [ "$ok" = 1 ]; then faits=$((faits + 1)); else echo "    $nom a echoue"; rm -f "$DST/${nom}_cugan${S}x.mp4"; rates=$((rates + 1)); fi
done
rm -rf "$WORK"
echo
echo "$faits film(s) agrandi(s), $gardes deja faits, $rates echec(s)."
echo "Relance ensuite 'Recadrer...' et 'Etendre...' : ils refont les films en partant des versions agrandies."
[ "$rates" = 0 ] || fin "Certains films ont echoue. Previens Claude."
fin "Termine." 0
