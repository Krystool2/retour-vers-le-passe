#!/bin/bash
# Builds the launcher "Retour vers le Passe" and its package for this system, in dist/:
#   macOS: dist/Retour vers le Passe.app (the engine's sources in Contents/Resources/moteur, SDL2 inside the app)
#   Linux: dist/RetourVersLePasse/ (the program, its moteur folder)
#   Windows (Git Bash with llvm-mingw): dist/RetourVersLePasse/ (RetourVersLePasse.exe, SDL2.dll, moteur)
# The package holds the engine's sources, our corrections and tools: nothing from the game (no disc image, no game file, no
# generated C++, no built game). Each player builds the game from their own disc, with the launcher.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
OUT="$ROOT/dist"
SYS="$(uname -s)"
CXX="${CXX:-c++}"
mkdir -p "$OUT"

echo "== the launcher"
# the fonts go into the program (SIL Open Font License 1.1: launcher/fonts/OFL-*.txt)
python3 - <<'PY'
import pathlib
root = pathlib.Path("launcher")
out = ["// made by scripts/launcher.sh from launcher/fonts/*.ttf (SIL Open Font License 1.1, see launcher/fonts/OFL-*.txt)"]
for name, f in (("kOrbitron", "Orbitron.ttf"), ("kRajdhani", "Rajdhani-SemiBold.ttf")):
    d = (root / "fonts" / f).read_bytes()
    out.append(f"static const unsigned char {name}[{len(d)}] = {{" + ",".join(map(str, d)) + "};")
(root / "fonts.inc").write_text("\n".join(out) + "\n")
PY
case "$SYS" in
  Darwin)
    # the SDL2 of the Mac's own Homebrew (/opt/homebrew on Apple chips): an old Intel one in /usr/local cannot be linked
    SDL_CONFIG=sdl2-config
    for c in /opt/homebrew/bin/sdl2-config "$(brew --prefix 2> /dev/null)/bin/sdl2-config"; do [ -x "$c" ] && SDL_CONFIG="$c" && break; done
    SDL_CFLAGS="$("$SDL_CONFIG" --cflags)"; SDL_PREFIX="$("$SDL_CONFIG" --prefix)"
    "$CXX" -std=c++17 -O2 -mmacosx-version-min=11.0 launcher/main.cpp launcher/platform.cpp launcher/ttf.cpp launcher/image.cpp $SDL_CFLAGS \
      "$SDL_PREFIX/lib/libSDL2.dylib" -o "$OUT/launcher" ;;
  Linux)
    "$CXX" -std=c++17 -O2 launcher/main.cpp launcher/platform.cpp launcher/ttf.cpp launcher/image.cpp $(sdl2-config --cflags --libs) -o "$OUT/launcher" ;;
  *)
    # Windows paths (D:/a/...) for the MinGW compiler, which does not read Git Bash's /d/a/...
    SDL="$ROOT/third_party/sdl2"; W_OUT="$OUT"
    if command -v cygpath > /dev/null; then SDL="$(cygpath -m "$SDL")"; W_OUT="$(cygpath -m "$OUT")"; fi
    # the launcher's icon (launcher/icone.ico) inside the program, for the Explorer, the taskbar and the window
    ICON_OBJ=""; RC=""
    for r in "$(dirname "$(command -v "$CXX")")/windres" "$(dirname "$(command -v "$CXX")")/llvm-windres" windres llvm-windres x86_64-w64-mingw32-windres; do
      command -v "$r" > /dev/null 2>&1 && RC="$r" && break
    done
    if [ -n "$RC" ] && (cd launcher && "$RC" icone.rc -O coff -o "$W_OUT/icone.o"); then ICON_OBJ="$W_OUT/icone.o"; else echo "   (no windres: the program has no icon)"; fi
    "$CXX" -std=c++17 -O2 launcher/main.cpp launcher/platform.cpp launcher/ttf.cpp launcher/image.cpp $ICON_OBJ -I"$SDL/include/SDL2" -static -lmingw32 "$SDL/lib/libSDL2main.a" "$SDL/lib/libSDL2.dll.a" \
      -lcomdlg32 -lshell32 -lole32 -mwindows -o "$W_OUT/launcher-windows.exe"
    # everything of the compiler inside the program (libstdc++, libgcc, winpthread): only SDL2.dll goes beside it
    if command -v objdump > /dev/null && objdump -p "$OUT/launcher-windows.exe" | grep -i "DLL Name" | grep -i -v -E "SDL2|KERNEL32|USER32|ADVAPI32|SHELL32|ole32|comdlg32|msvcrt|api-ms-win|ucrtbase|GDI32|IMM32|WINMM|VERSION|SETUPAPI|OLEAUT32"; then
      echo "the launcher needs a DLL that the package does not hold"; exit 1
    fi ;;
esac
if [ ! -f "$OUT/launcher" ] && [ ! -f "$OUT/launcher-windows.exe" ]; then echo "the launcher was not built"; ls -la "$OUT"; exit 1; fi

echo "== the engine's sources (no game file)"
STAGE="$OUT/moteur"
rm -rf "$STAGE"; mkdir -p "$STAGE"
# what git knows, plus our own folders; never games/, build/, generated/, dist/ or a disc image
{ git ls-files; git ls-files --others --exclude-standard; } | grep -v -E '^(games|build|generated|dist|isos|tools)/' |
  grep -v -E '\.(iso|chd|cso|bin|cue|img|elf|ps2|state|7z|zip|rar)$' | sort -u |
  while read -r f; do [ -f "$f" ] && mkdir -p "$STAGE/$(dirname "$f")" && cp -p "$f" "$STAGE/$f"; done
# the version: the sources' checksum, so that the launcher copies them again after an update
( cd "$STAGE" && find . -type f | LC_ALL=C sort | xargs cat | (shasum 2> /dev/null || sha1sum) | cut -c1-16 ) > "$STAGE/VERSION"
echo "   $(find "$STAGE" -type f | wc -l | tr -d ' ') files, version $(cat "$STAGE/VERSION")"

echo "== the package"
# the launcher's version is the release's tag (GitHub sets it): the "Mettre à jour" button compares it with the latest release.
# A launcher built by hand has none, and does not replace itself.
LANCEUR_VERSION="${GITHUB_REF_TYPE:-}"; [ "$LANCEUR_VERSION" = tag ] && LANCEUR_VERSION="$GITHUB_REF_NAME" || LANCEUR_VERSION=""
case "$SYS" in
  Darwin)
    APP="$OUT/Retour vers le Passe.app"
    rm -rf "$APP"; mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$APP/Contents/Frameworks"
    mv "$OUT/launcher" "$APP/Contents/MacOS/RetourVersLePasse"
    mv "$STAGE" "$APP/Contents/Resources/moteur"
    [ -z "$LANCEUR_VERSION" ] || echo "$LANCEUR_VERSION" > "$APP/Contents/Resources/version-lanceur.txt"
    cp "$ROOT/launcher/icone.icns" "$APP/Contents/Resources/icone.icns"  # the app's icon in the Finder and the Dock
    cp "$SDL_PREFIX/lib/libSDL2-2.0.0.dylib" "$APP/Contents/Frameworks/"
    install_name_tool -change "$(otool -L "$APP/Contents/MacOS/RetourVersLePasse" | awk '/libSDL2/{print $1; exit}')" \
      "@executable_path/../Frameworks/libSDL2-2.0.0.dylib" "$APP/Contents/MacOS/RetourVersLePasse"
    cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>Retour vers le Passe</string>
  <key>CFBundleDisplayName</key><string>Retour vers le Passé</string>
  <key>CFBundleIdentifier</key><string>fr.retourverslepasse.launcher</string>
  <key>CFBundleExecutable</key><string>RetourVersLePasse</string>
  <key>CFBundleIconFile</key><string>icone</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>LSMinimumSystemVersion</key><string>11.0</string>
  <key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
    # Homebrew's SDL2 is now sdl2-compat, which loads SDL3 at start: SDL3 goes in the app too, where sdl2-compat looks for it
    # (next to the program and next to libSDL2)
    for d in "$SDL_PREFIX/lib" /opt/homebrew/lib "$(brew --prefix sdl3 2> /dev/null)/lib"; do
      if [ -f "$d/libSDL3.0.dylib" ]; then
        cp "$d/libSDL3.0.dylib" "$APP/Contents/Frameworks/"
        cp "$d/libSDL3.0.dylib" "$APP/Contents/MacOS/"
        break
      fi
    done
    if otool -L "$APP/Contents/Frameworks/libSDL2-2.0.0.dylib" 2> /dev/null | grep -q SDL3 || strings "$APP/Contents/Frameworks/libSDL2-2.0.0.dylib" 2> /dev/null | grep -q libSDL3; then
      [ -f "$APP/Contents/MacOS/libSDL3.0.dylib" ] || { echo "   SDL3 is missing: brew install sdl3, then build the launcher again" >&2; exit 1; }
    fi
    # The program starts through a small script that tells macOS where SDL3 is (the app, then Homebrew): sdl2-compat finds it then
    mv "$APP/Contents/MacOS/RetourVersLePasse" "$APP/Contents/MacOS/RetourVersLePasse-bin"
    cat > "$APP/Contents/MacOS/RetourVersLePasse" <<'RUN'
#!/bin/sh
here="$(cd "$(dirname "$0")" && pwd)"
export DYLD_FALLBACK_LIBRARY_PATH="$here:$here/../Frameworks:/opt/homebrew/lib:/usr/local/lib:/usr/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
exec "$here/RetourVersLePasse-bin" "$@"
RUN
    chmod +x "$APP/Contents/MacOS/RetourVersLePasse"
    codesign --force --deep -s - "$APP" 2> /dev/null || true
    echo "   $APP" ;;
  *)
    PKG="$OUT/RetourVersLePasse"
    rm -rf "$PKG"; mkdir -p "$PKG"
    mv "$STAGE" "$PKG/moteur"
    [ -z "$LANCEUR_VERSION" ] || echo "$LANCEUR_VERSION" > "$PKG/version-lanceur.txt"
    # (Git Bash takes "name" for "name.exe" too, so the Windows program is built under another name and named here)
    if [ "$SYS" = Linux ]; then mv "$OUT/launcher" "$PKG/RetourVersLePasse"
    else mv "$OUT/launcher-windows.exe" "$PKG/RetourVersLePasse.exe"; cp "$ROOT/third_party/sdl2/bin/SDL2.dll" "$PKG/"; fi
    echo "   $PKG" ;;
esac
