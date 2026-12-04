#!/usr/bin/env bash
# Déploiement PC -> Pi : copie les sources dans ~/pedal-bridge-build/src et
# compile dans ~/pedal-bridge-build/build. N'installe rien dans le système.
#
#   bash scripts/deploy.sh            (hôte par défaut : pi-dev)
#   PB_HOST=autre bash scripts/deploy.sh
set -euo pipefail

HOST="${PB_HOST:-pi-dev}"
REMOTE="${PB_REMOTE_DIR:-pedal-bridge-build}"

cd "$(dirname "$0")/.."

echo "== Copie des sources vers $HOST:~/$REMOTE/src"
# tar -m met l'heure actuelle sur tout. gros_morceau.py ou un .kit plus récent
# qu'un gros morceau = gros morceau périmé (le pont le refait, et refuse de
# changer de chanson en jouant) : ceux qui n'ont pas changé gardent leur heure.
GARDER='scripts/gros_morceau.py scripts/kits/*.kit'
ssh "$HOST" "mkdir -p '$REMOTE/src/.heures' && cd '$REMOTE/src' && \
  for f in $GARDER; do [ -f \"\$f\" ] && cp -p \"\$f\" \".heures/\${f//\//_}\"; done; true"
tar -cf - CMakeLists.txt README.md common lv2 client tools tests scripts \
  | ssh "$HOST" "cd '$REMOTE/src' && tar -xf - -m"
ssh "$HOST" "cd '$REMOTE/src' && for f in $GARDER; do b=\".heures/\${f//\//_}\"; \
  [ -f \"\$b\" ] && cmp -s \"\$f\" \"\$b\" && touch -r \"\$b\" \"\$f\"; done; true"

echo "== Compilation sur $HOST"
ssh "$HOST" "cd '$REMOTE' && cmake -S src -B build -DCMAKE_BUILD_TYPE=Release > /dev/null && cmake --build build -j4"

echo "== OK. Pour tester : bash scripts/test.sh"
