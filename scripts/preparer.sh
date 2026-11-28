#!/usr/bin/env bash
# « Préparer » : fabrique ou met à jour le gros morceau de TOUS les kits
# (~/dls-batterie/gros/<kit>.h2song), avant de verrouiller la carte SD : avec
# la carte verrouillée, un gros morceau refait serait perdu à l'extinction et
# refait à chaque démarrage.
#
# Même règle que le pont (big_stale) : refait s'il manque, si son index manque,
# ou s'il est plus vieux que le .kit, qu'une chanson ou que gros_morceau.py.
#
#   bash scripts/preparer.sh [-f]      (-f : tout refaire)
set -u
S="$(dirname "$(readlink -f "$0")")"
SONGS="${PB_SONGS:-/var/pipedal/audio_uploads/DLS Drums}"
OUT="$HOME/dls-batterie/gros"
force=0; [ "${1:-}" = -f ] && force=1

[ -d "$SONGS" ] || { echo "préparer : dossier des chansons absent : $SONGS"; exit 1; }
mkdir -p "$OUT"
rc=0
for kit in "$S"/kits/*.kit; do
  name="$(basename "$kit" .kit)"
  big="$OUT/$name.h2song"
  stale=$force
  if [ ! -s "$big" ] || [ ! -e "$big.index.txt" ] || [ "$kit" -nt "$big" ] || [ "$S/gros_morceau.py" -nt "$big" ]; then
    stale=1
  elif [ -n "$(find "$SONGS" -name '*.h2song' -newer "$big" -print -quit)" ]; then
    stale=1
  fi
  if [ "$stale" = 0 ]; then echo "préparer : $name : à jour"; continue; fi
  if msg="$(python3 "$S/gros_morceau.py" "$SONGS" "$kit" "$big" 2>&1)"; then
    echo "préparer : $name : $(tail -1 <<<"$msg")"
  else
    echo "préparer : $name : échec : $(tail -1 <<<"$msg")"; rc=1
  fi
done
sync
exit $rc
