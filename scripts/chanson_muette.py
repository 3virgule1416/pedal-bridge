#!/usr/bin/env python3
"""Chansons « muettes » : les parties d'une chanson (Verse, Pre-Chorus,
Chorus, Bridge, Outro), chacune une mesure SANS aucune note. Pour jouer avec
le looper seul : chaque partie garde sa boucle, B change de partie, End
arrête ; avec le métronome allumé, on n'entend que le clic.

    python3 chanson_muette.py MODELE.h2song DOSSIER

Écrit DOSSIER/4-4.h2song et DOSSIER/3-4.h2song à partir de MODELE (une
chanson du dossier « DLS Drums » : on garde son en-tête et sa liste
d'instruments, on remplace ses patterns). Pas d'intro, pas de fill : on
passe d'une partie à l'autre sans rien jouer ; End : l'outro vide (pas de
coup final).
"""
import os
import re
import sys

PARTS = ["Verse", "Pre-Chorus", "Chorus", "Bridge", "Outro"]


def pattern(name, size):
    return ("<pattern>\n<name>%s</name>\n<info></info>\n<category>%s</category>\n<size>%d</size>\n"
            "<denominator>4</denominator>\n<noteList>\n</noteList>\n</pattern>" % (name, name, size))


def build(template, title, size):
    s = re.sub(r"<notes>[^<]*</notes>", "<notes></notes>", template, count=1)   # pas de style généré
    s = re.sub(r"<name>[^<]*</name>", "<name>%s</name>" % title, s, count=1)
    # Kit d'origine (gros_morceau.py en a besoin pour transposer les
    # instruments ; ici aucune note, n'importe quel kit connu convient).
    s = re.sub(r"\s*<last_loaded_drumkit_name>[^<]*</last_loaded_drumkit_name>", "", s)
    s = s.replace("<notes></notes>", "<notes></notes>\n <last_loaded_drumkit_name>GMRockKit</last_loaded_drumkit_name>", 1)
    a, b = s.find("<patternList>"), s.find("</patternList>")
    q, e = s.find("<patternSequence>"), s.find("</patternSequence>")
    if min(a, b, q, e) < 0:
        raise SystemExit("modèle sans patternList ou patternSequence")
    pats = "\n  ".join(pattern(p, size) for p in PARTS)
    return (s[:a] + "<patternList>\n  " + pats + "\n " + s[b:q] +
            "<patternSequence>\n  <group>\n   <patternID>Verse</patternID>\n  </group>\n " + s[e:])


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    template = open(sys.argv[1], encoding="utf-8").read()
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    for title, size, f in (("Metronome 4/4", 192, "4-4.h2song"), ("Metronome 3/4", 144, "3-4.h2song")):
        path = os.path.join(out, f)
        open(path, "w", encoding="utf-8", newline="").write(build(template, title, size))
        print(path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
