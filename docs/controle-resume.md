# Aide-mémoire : contrôles au pied

Résumé de [controle.md](controle.md), état au 2026-11-29. Les noms entre
guillemets sont ceux affichés sur l'écran du MIDI Captain.

- **Court / long** : un appui long dure 0,5 s. Sur un
  bouton qui a une action longue, l'action courte part au relâchement.
- Tout ce qui touche la batterie ou les boucles part **au prochain 1** (la
  mesure suivante), sauf mention contraire.

## Navigation

| Geste | Effet |
|---|---|
| **B long** (Axe) | page suivante du tour : **PEDAL → LOOP → DRUM → PEDAL** |
| « Drum » (LOOP, bouton 5) | va sur DRUM |
| « Exit » (bouton 5) | revient d'où l'on vient : DRUM → LOOP ; BROWSE et PARTS → DRUM |
| « Brwse » (DRUM, bouton 4) | va sur BROWSE ; **long** : va sur PARTS |

Pages : 0 PEDAL, 1 DRUM, 2 BROWSE, 3 PARTS, 4 LOOP, 5 START (démarrage), 6
SAVES (à venir).

## Double switch de l'Axe (A, B)

| Page | A court | A long | B court | B long |
|---|---|---|---|---|
| PEDAL | preset précédent | — | preset suivant | → LOOP |
| LOOP, DRUM, BROWSE, PARTS | Play / Stop | End (outro, puis arrêt) | Part ▶ | page suivante du tour |

- **Stop (A)** = pause de répétition : le prochain Play reprend **la même
  partie**, sans intro, avec sa boucle.
- **End (A long)** : l'outro, puis l'arrêt (si la partie a une boucle,
  l'outro attend la fin de son tour) ; le prochain Play repart **du début**
  (intro, puis la première partie). Nouvelle chanson : aussi du début.
- **B (Part ▶)** : si la partie a une boucle, le changement attend la **fin de
  la boucle** (la transition joue sur sa dernière mesure) ; sinon, la mesure
  suivante.

Si le pont ne tourne pas, A et B reviennent à PiPedal (presets) et le Captain
revient sur PEDAL.

## PEDAL (page 0) : PiPedal

Tes liaisons dans PiPedal (CC 1 à 10, canal 1). Les DEL suivent PiPedal :

- bouton lié à un effet : couleur de l'icône de l'effet, vive s'il est
  actif, à 5 % sinon ;
- boutons 6 à 10 : snapshots 1 à 5 (à lier une fois dans les liaisons MIDI
  système de PiPedal : Snapshot 1 à 5 = CC 6 à 10), vifs si choisis ;
- éclair blanc au changement de preset.

## LOOP (page 4) : jouer avec les boucles

| | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **Haut** | « Part< » partie ◀ | « Part> » partie ▶ | « Clear » la boucle *(long : toutes)* | « Saves » *(à venir)* | « Drum » → DRUM |
| **Bas** | « Rec » Rec / Dub | « Play » Play / Mute | « Undo » *(long : Redo)* | « Fill » *(long : Break)* | « Loops » boucles on/off *(long : batterie on/off)* |

- **Une boucle par partie** : Verse = boucle 1, Pre-Chorus = 2, Chorus = 3,
  Bridge = 4 (intro et outro : pas de boucle). Les boutons 1 et 2 (et B)
  changent de partie ; la boucle choisie suit. Au changement de partie, la
  boucle de l'ancienne s'arrête pile sur le 1 et celle de la nouvelle **repart
  à son début** ; partie sans boucle : batterie seule. Pendant un fill ou un
  break, la boucle continue.
- **Rec sur une boucle vide** : enregistre à partir du prochain début de
  phrase de la partie ; 2e appui : fin à la fin de la phrase en cours. **À l'arrêt** : un tour de décompte (clic du métronome, sans
  batterie), puis la batterie et l'enregistrement partent ensemble.
- **Rec sur une boucle pleine** : superposition, qui commence **au début de la
  boucle** ; 2e appui : elle finit au début de la boucle. Le pont fait ce
  calage lui-même.
- **Appui pendant l'attente** (le 6 clignote) : annule.
- **Undo** annule les superpositions, jamais la prise de départ (Clear pour
  l'effacer) ; Redo refait ce qu'Undo a annulé.
- **Couleurs de Rec et Play** : vide rouge pâle · en attente orange
  clignotant · enregistrement rouge · superposition jaune · lecture vert ·
  muette bleu · arrêt vert pâle.
- **« Loops »** : vert (boucles), bleu (coupées), gris (aucune) ; DEL du milieu
  rouge : batterie coupée.
- **« Drum » bat le tempo** : pâle entre les temps, éclair blanc à chaque
  temps, **orange sur le dernier temps** (« appuie maintenant ») et **rouge au
  début** de la boucle choisie (sans boucle : du tour). À l'arrêt : au tempo
  réglé, sans rouge ni orange.

## DRUM (page 1) : la batterie

| | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **Haut** | « Tap » *(long : métronome)* | « BPM- » *(tenu : continu)* | « BPM+ » *(tenu : continu)* | « Brwse » → BROWSE *(long : → PARTS)* | « Exit » → LOOP |
| **Bas** | « Fill » *(long : Crash)* | « Var< » *(long : batterie légère)* | « Var> » *(long : Fill long)* | « Part< » *(long : Intro)* | « Drum » batterie on/off *(long : Break)* |

- **Tap** bat le tempo (vert si le métronome est allumé), rouge sur le 1.
- **Fill** : fill de la partie, qui finit avec la mesure. **Crash** : un coup
  sur le prochain 1.
- **Var ◀ ▶** : variation de la partie, en rond (après la dernière : A). **Batterie légère** : grosse caisse et
  caisse claire coupées (Var< blanc) ; rappui pour les remettre.
- **Fill long** : deux fills à la suite.
- **Part ◀** : partie précédente (B fait Part ▶). **Intro** : rejoue l'intro.
- **Batterie on/off** : coupée tout de suite (bouton rouge), revient pile sur
  le prochain 1. **Break** : une mesure de silence, puis le groove reprend.

## BROWSE (page 2) : choisir la chanson

| | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **Haut** | « Styl< » *(long : Kit ◀)* | « Styl> » *(long : Kit ▶)* | « Type< » | « Type> » | « Exit » → DRUM |
| **Bas** | « Beat< » | « Beat> » | « Part< » | « Part> » | « Metr » métronome |

- **Avec des boucles** : pas de démo ; Play joue ta partie et sa boucle, et
  Style, Type, Beat changent la batterie à la mesure suivante sous ta boucle
  (même partie). Part ◀ ▶ (8, 9) : comme B.
- Sans boucles, en jouant, BROWSE fait la **démo** : toute la chanson défile (intro,
  couplets, refrains, bridge, outro, puis une mesure sans batterie) ; Part ◀ ▶
  avancent ou reculent dans toute la chanson.
- **Kit ◀ ▶** : change le kit (~2,5 s ; en jouant, reprise à la mesure 1).
- Metronome : vert allumé, rouge éteint.

## PARTS (page 3) : régler intro, parties, outro

| | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **Haut** | « Intr » Intro | « Vers » Verse | « PreC » Pre-Chorus | « Chor » Chorus | « Exit » → DRUM |
| **Bas** | « Brdg » Bridge | « Outr » Outro | « AutF » AutoFill | « Back » | « Next » |

- Toucher une partie la **sélectionne** et la fait **boucler** (à l'arrêt :
  Play la lance). **Back / Next** changent sa valeur : variation (None, A…),
  intro (Off, Metronome, A…), outro. Retenu par chanson.
- Couleurs : une par partie (Intro bleu, Verse vert, Pre-Chorus turquoise,
  Chorus orange, Bridge violet, Outro magenta), vive si sélectionnée ;
  None / Off : DEL du milieu rouge. AutoFill vert / rouge.

## SAVES (page 6) : morceaux sauvés

On y va par « Saves » (LOOP, bouton 4) ; « Exit » revient sur LOOP.

| | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **Haut** | « Prev » morceau ◀ *(long : chanson ◀)* | « Next » morceau ▶ *(long : chanson ▶)* | « Load » charger *(long)* | « New » nouveau *(long)* | « Exit » → LOOP |
| **Bas** | « Save » sauver (nouveau) | « Overw » écraser le morceau chargé *(long)* | « Lstn » écouter *(à venir)* | — | « Del » effacer *(long)* |

- Un **morceau** = la batterie (chanson, kit, tempo, variations, intro,
  outro) + les boucles, chacune avec sa partie. Plusieurs par chanson,
  nommés « Rock 1 », « Rock 2 »… Charger, sauver : **à l'arrêt**.
- **Prev / Next** : les morceaux de la chanson en cours ; tenus : la chanson
  précédente ou suivante qui en a ; au bout de la liste, on revient au début.
  En arrivant sur SAVES : le morceau chargé, sinon le dernier choisi, sinon
  le plus récent.
- **Nom du morceau** : dans PiPedal, DLS Drum, section Song, sélecteur
  **Saved** (fichiers `.dlsm` du dossier « DLS Saved »). Choisir un morceau
  dans Saved le charge (à l'arrêt, sinon au prochain Stop). Saved n'est pas
  gardé dans les presets : changer de preset ne recharge pas de boucles.
- **Sans DLS Drum dans le preset** : SAVES le dit (rangée du bas rouge) ;
  choisir un preset avec DLS Drum et DLS Looper.
- **Couleurs** : Prev/Next cyan (gris : aucun) ; Load jaune (vert : déjà
  chargé) ; Save vert (orange : boucles changées depuis la sauvegarde ; rouge :
  carte verrouillée) ; Overw jaune si un morceau est chargé.
- **Carte verrouillée** : rien n'est sauvé ni effacé, la rangée du bas
  clignote rouge une seconde.
- **Effacer** met le morceau à la corbeille (`~/dls-morceaux/.corbeille`).
- **Sauvegarde automatique** (avant Load, New, ou une chanson d'une autre
  mesure) : seulement si du son a été **ajouté** depuis la dernière
  sauvegarde (enregistrement, superposition, Redo) ; Clear et Undo n'en
  déclenchent pas.
- **BROWSE avec des boucles** : Style, Type, Beat changent la batterie
  **sous tes boucles** (seulement les chansons de la même mesure, 3/4 ou
  4/4) ; BROWSE ne vide jamais les boucles. **Nouvelle chanson** : SAVES,
  Save puis New (tenu). Chanson d'une autre mesure choisie dans PiPedal :
  **refusée** (la chanson reste, la rangée du bas clignote rouge).
- **Tempo figé** tant qu'une boucle existe (BPM ±, Tap, Tempo refusés) ;
  Clear pour changer de tempo.

## START (page 5) : au démarrage du Pi

Le Captain passe tout seul sur START environ 5 s après le démarrage, pour
**18 s** (au moins 3 s après le dernier appui) ; le clignotement accélère vers
la fin. Chaque choix est une bascule (un 2e appui annule) :

| Bouton | Choix | Couleurs |
|---|---|---|
| Rangée du bas (6 à 10) | **PiPedal seul** (ni batterie ni looper) | orange clignotant → vert fixe |
| 5 (haut droite) | **Hotspot Wi-Fi** pour ce démarrage (PiPedal à http://192.168.60.1) | bleu clignotant → bleu fixe |
| 1 (haut gauche) | **Carte verrouillée** (on peut couper le courant) / normale | clignote dans la couleur actuelle (rouge verrouillée, vert normale) → l'autre couleur, fixe |

Changer l'état de la carte fait redémarrer le Pi (le Captain reste sur START
jusque-là). Sans appui : session complète, carte et Wi-Fi inchangés.

## Écran OLED

Il suit la page du Captain et montre ce que le Captain ne peut pas :

- **PEDAL** : le preset, le snapshot ; un effet activé ou désactivé : son nom
  et ON / OFF, 1,5 s.
- **DRUM** : Style > Type, Beat et kit, la partie et sa variation, le tempo,
  les temps de la mesure.
- **BROWSE** : Style, Type, Beat avec leur place (« 3/7 ») ; en bas, la démo,
  ou avec des boucles la partie qui joue.
- **PARTS** : la valeur choisie (None, Var. A…, Intro…) et sa place.
- **LOOP** : les 4 boucles (longueur, état), la progression du tour.
- **SAVES** : le morceau, sa place, chargé ou modifié.
- **Au démarrage** : l'animation, la fenêtre START (un choix changé passe en
  négatif), les étapes du démarrage, puis DAVIS quand tout est prêt.

## À venir

- Boucle globale par-dessus toutes les parties (un jour).
- SAVES, « Écouter » (bouton 8, un jour) : à l'arrêt, charger le morceau et
  jouer toute la chanson une fois (ordre de la démo, chaque partie au moins
  un tour de sa boucle), puis s'arrêter ; en jouant : refusé.
- Installateur pour un Pi neuf.
- Un jour : mode libre (le tempo déduit de la première boucle) ; chanson
  programmée (tours fixés par partie, enchaînement tout seul).
