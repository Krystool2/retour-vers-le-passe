#!/bin/bash
# Upscales the textures taken off the disc (Textures/SLES-55172/originales -> replacements) with Real-CUGAN, x2 by default.
# Usage: agrandir_textures.sh <Textures/SLES-55172 folder> [2|3|4]
# The game finds each picture by the code in its name (lyoko-... or decor-..., outils/extraire.cpp), so the names are kept.
# It can be run again: pictures already in replacements are kept (a pack installed by hand too).
export LC_ALL=C
DOSSIER="${1:?dossier Textures/SLES-55172}"
S="${2:-2}"
case "$S" in 2|3|4) ;; *) S=2 ;; esac
OUTIL="$(cd "$(dirname "$0")" && pwd)/realcugan"
here="$(cd "$(dirname "$0")/.." && pwd)"
fin() { echo; echo "$1"; exit "${2:-1}"; }
case "$(uname -s)" in Darwin) CUGAN_OS=macos ;; Linux) CUGAN_OS=ubuntu ;; *) CUGAN_OS=windows ;; esac

SRC="$DOSSIER/originales" DST="$DOSSIER/replacements" WORK="$DOSSIER/.travail"
[ -d "$SRC" ] || fin "Aucune texture extraite : lance d'abord « Extraire les textures du disque »."

# the tool, downloaded once and shared with the films (github.com/nihui/realcugan-ncnn-vulkan)
CUGAN=$(find "$OUTIL" \( -name realcugan-ncnn-vulkan -o -name realcugan-ncnn-vulkan.exe \) -type f 2> /dev/null | head -1)
if [ -z "$CUGAN" ]; then
  echo "== Téléchargement de Real-CUGAN (une seule fois)"
  URL=$(curl -sL https://api.github.com/repos/nihui/realcugan-ncnn-vulkan/releases/latest | grep -o "https://[^\"]*${CUGAN_OS}\\.zip" | head -1)
  [ -n "$URL" ] || fin "Impossible de trouver Real-CUGAN sur GitHub (pas d'internet ?)."
  mkdir -p "$OUTIL" && curl -L --fail -o "$OUTIL/cugan.zip" "$URL" || fin "Le téléchargement a échoué."
  . "$here/scripts/fetch_lib.sh"
  { fetch_unzip "$OUTIL" cugan.zip && rm "$OUTIL/cugan.zip"; } || fin "Le fichier téléchargé est abîmé."
  CUGAN=$(find "$OUTIL" \( -name realcugan-ncnn-vulkan -o -name realcugan-ncnn-vulkan.exe \) -type f | head -1)
  [ -n "$CUGAN" ] || fin "Real-CUGAN est introuvable après le téléchargement."
  chmod +x "$CUGAN"
  xattr -dr com.apple.quarantine "$OUTIL" 2> /dev/null
fi
MODELS="$(dirname "$CUGAN")/models-se"

# what is still to do, copied into one folder so that Real-CUGAN loads its model once (it reads RGB and RGBA pictures)
rm -rf "$WORK"; mkdir -p "$WORK/in" "$WORK/out" "$DST"
total=0 gardes=0
while IFS= read -r f; do
  total=$((total + 1))
  nom=$(basename "$f")
  if [ -f "$DST/$nom" ]; then gardes=$((gardes + 1)); continue; fi
  cp "$f" "$WORK/in/$nom"
done < <(find "$SRC" -type f -name '*.png')
[ "$total" -gt 0 ] || fin "Aucune texture dans $SRC : relance « Extraire les textures du disque »."
reste=$(find "$WORK/in" -type f -name '*.png' | wc -l | tr -d ' ')
echo "$total textures, $gardes déjà agrandies, $reste à faire (x$S, sur la carte graphique)."
if [ "$reste" -gt 0 ]; then
  echo "== Agrandissement... (de quelques minutes à une heure selon la carte graphique)"
  "$CUGAN" -i "$WORK/in" -o "$WORK/out" -s "$S" -n 0 -m "$MODELS" -f png || fin "Real-CUGAN a échoué (carte graphique sans Vulkan ?)."
  faits=0
  for f in "$WORK"/out/*.png; do
    [ -f "$f" ] || continue
    mv -f "$f" "$DST/$(basename "$f")" && faits=$((faits + 1))
  done
  echo "$faits textures agrandies."
fi
rm -rf "$WORK"
fin "Terminé : relance le jeu, les textures agrandies sont prises toutes seules." 0
