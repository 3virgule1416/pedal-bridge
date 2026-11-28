#!/usr/bin/env bash
# Démarrage de la session DLS au démarrage du Pi (service dls-session).
#
# Fenêtre de choix de 8 s sur la page START du Captain (pb_demarrage), trois
# options indépendantes, chacune en bascule (un deuxième appui annule) :
#   rangée du bas       : PiPedal seul (ni JACK, ni Hydrogen, ni SooperLooper, ni le pont)
#   bouton 5 (haut dr.) : hotspot Wi-Fi pour ce démarrage (pb_hotspot ; sinon éteint)
#   bouton 1 (haut g.)  : carte SD verrouillée / normale (effet au prochain démarrage)
#
#   bash scripts/dls-demarrage.sh
set -u
B="${PB_BUILD:-$HOME/pedal-bridge-build/build}"
S="$(dirname "$(readlink -f "$0")")/session.sh"

lock_now=0
grep -q 'overlayroot=tmpfs' /proc/cmdline && lock_now=1

choix="$("$B/pb_demarrage" --lock "$lock_now" | grep '^CHOIX' | tail -1)"
pedal=0; wifi=0; lock=$lock_now
for kv in ${choix#CHOIX }; do
  case "$kv" in
    pedal=*) pedal=${kv#pedal=} ;;
    wifi=*) wifi=${kv#wifi=} ;;
    lock=*) lock=${kv#lock=} ;;
  esac
done
echo "dls-demarrage : $choix (carte verrouillée maintenant : $lock_now)"

# Hotspot : seulement pour ce démarrage (éteint sinon). En arrière-plan : il
# attend PiPedal, la session n'a pas à l'attendre.
if [ "$wifi" = 1 ]; then "$B/pb_hotspot" on & else "$B/pb_hotspot" off & fi

# Verrouillage de la carte : changé seulement si on l'a demandé ; prend effet
# au prochain démarrage (outil root dédié, autorisé sans mot de passe).
# Avant de verrouiller : gros morceaux de tous les kits à jour (préparer).
# dls-verrou redémarre le Pi : la session n'est pas lancée.
if [ "$lock" != "$lock_now" ]; then
  if [ -x /usr/local/sbin/dls-verrou ]; then
    if [ "$lock" = 1 ]; then
      bash "$(dirname "$S")/preparer.sh"
      sudo -n /usr/local/sbin/dls-verrou on
    else
      sudo -n /usr/local/sbin/dls-verrou off
    fi || echo "dls-demarrage : échec du changement de verrouillage"
  else
    echo "dls-demarrage : verrouillage de la carte non installé (dls-verrou), demande ignorée"
  fi
fi

if [ "$pedal" = 1 ]; then
  echo "dls-demarrage : PiPedal seul, la session n'est pas lancée"
  wait
  exit 0
fi
echo "dls-demarrage : session complète"
# Le service démarre sans attendre PiPedal (fenêtre plus tôt) : l'attendre ici.
for _ in $(seq 1 120); do systemctl is-active -q pipedald && break; sleep 0.5; done
bash "$S" start
st=$?
wait
exit $st
