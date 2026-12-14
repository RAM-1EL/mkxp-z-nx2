#!/bin/bash
# Packs a release of mkxp-z NX2: dist/mkxp-z-nx2-<version>.zip, laid out as the
# SD card's root (switch/mkxp-z-nx2.nro, mkxp/games/, mkxp/fonts/).
#   switch/tools/make-release.sh            # uses the NRO already built
# The version is APP_VERSION in switch/native/Makefile. Refuses an NRO that
# still holds a path of the build machine's home folder.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(dirname "$(dirname "$HERE")")"
NRO="$REPO/switch/native/mkxp-z-nx2.nro"
ELF="$REPO/switch/native/mkxp-z-nx2.elf"
VER="$(sed -n 's/^APP_VERSION[[:space:]]*:=[[:space:]]*//p' "$REPO/switch/native/Makefile")"
[ -n "$VER" ] || { echo "no APP_VERSION in switch/native/Makefile" >&2; exit 1; }
[ -f "$NRO" ] && [ -f "$ELF" ] || { echo "build first: switch/native/build.sh all" >&2; exit 1; }

"$HERE/nand-guard.sh" "$ELF"
if strings -n 6 "$NRO" | grep -q "$HOME"; then
	echo "refused: the NRO contains paths under $HOME (rebuild switch/ruby-nx with its current scripts)" >&2
	exit 1
fi

OUT="$REPO/dist"
STAGE="$OUT/stage-$VER"
rm -rf "$STAGE"
mkdir -p "$STAGE/switch" "$STAGE/mkxp/games" "$STAGE/mkxp/fonts"
cp "$NRO" "$STAGE/switch/mkxp-z-nx2.nro"

cat > "$STAGE/mkxp/games/PUT-YOUR-GAMES-HERE.txt" <<'EOF'
Put your games here: one folder (with Game.ini inside) or one .mkxpz / .zip
archive per game. Use your own copies, downloaded from the games' creators.

Mettez vos jeux ici : un dossier (avec Game.ini dedans) ou une archive
.mkxpz / .zip par jeu. Utilisez vos propres copies, téléchargées chez les
créateurs des jeux.
EOF
cat > "$STAGE/mkxp/fonts/FONTS.txt" <<'EOF'
Optional. A game that needs a Windows font (Arial, Tahoma, Verdana...): copy
the .ttf from your own PC (C:\Windows\Fonts) into this folder.

Facultatif. Pour un jeu qui demande une police de Windows (Arial, Tahoma,
Verdana...) : copiez le .ttf depuis votre PC (C:\Windows\Fonts) dans ce dossier.
EOF
cat > "$STAGE/README.txt" <<EOF
mkxp-z NX2 $VER - RPG Maker XP / VX / VX Ace games on the Nintendo Switch 2 (kaiHEN)

1. Copy the "switch" and "mkxp" folders to the root of your SD card.
2. Put your games in sdmc:/mkxp/games/ (see the text file there).
3. Start mkxp-z NX2 from the homebrew menu.

Games that work and bug reports: the project's front page. Full guide
(controls, settings, saves): switch/README.md in the repository.
Source code: GPL-2.0, same repository.

1. Copiez les dossiers "switch" et "mkxp" à la racine de la carte SD.
2. Mettez vos jeux dans sdmc:/mkxp/games/ (voir le fichier texte dedans).
3. Lancez mkxp-z NX2 depuis le menu homebrew.
EOF

ZIP="$OUT/mkxp-z-nx2-$VER.zip"
rm -f "$ZIP"
(cd "$STAGE" && zip -q -r -X "$ZIP" switch mkxp README.txt)
rm -rf "$STAGE"
echo "$ZIP"
(cd "$OUT" && sha256sum "$(basename "$ZIP")")
