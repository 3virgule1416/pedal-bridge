/*
 * pb_demarrage : fenêtre de choix au démarrage du Pi (service dls-session).
 *
 * Dès que le MIDI Captain est là, il passe sur sa page 5 « START » (canal 2,
 * CC 61 à 70 : rien n'y est lié dans PiPedal, les appuis ne déclenchent rien
 * ailleurs) pendant 8 s. Trois options indépendantes, chacune en bascule (un
 * deuxième appui annule) :
 *
 *   rangée du bas (6 à 10) : PiPedal seul (sans batterie ni looper)
 *                            clignote en orange ; choisi : vert fixe
 *   bouton 5 (haut droite)  : hotspot Wi-Fi pour ce démarrage
 *                            clignote en bleu ; choisi : bleu fixe
 *   bouton 1 (haut gauche)  : carte SD verrouillée (read-only)
 *                            rouge = verrouillée, vert = normale ; clignote
 *                            dans la couleur de l'état actuel (--lock 0|1) ;
 *                            changé : l'autre couleur, fixe
 *
 * À la fin : Captain sur la page 0 (PEDAL), DEL éteintes (pb_leds les
 * repeint), et une ligne sur la sortie standard, lue par dls-demarrage.sh :
 *   CHOIX pedal=0|1 wifi=0|1 lock=0|1
 * Captain absent après 30 s : CHOIX avec les valeurs par défaut.
 *
 * Pendant la fenêtre, /dev/shm/pb-demarrage existe : pb_leds ne peint pas.
 *
 * Au démarrage du Pi, le Captain (alimenté par le Pi) est vu sur l'USB bien
 * avant que son programme soit prêt : il ignore alors le changement de page,
 * et il ne répond à rien (on ne peut pas lui demander s'il est prêt). La page
 * START et les DEL lui sont donc renvoyées toutes les 0,5 s dès le début,
 * jusqu'au premier appui : START s'affiche dès qu'il est prêt. La fenêtre
 * dure 8 s, mais pas moins que jusqu'à 20 s après le démarrage du Pi
 * (PB_DEMARRAGE_MIN, le temps que le Captain démarre) ; après chaque appui,
 * il reste au moins 3 s pour se raviser. Le moment du premier appui est noté
 * au journal (pour régler PB_DEMARRAGE_MIN).
 *
 *   pb_demarrage [--lock 0|1] [secondes, défaut 8]
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *FLAG = "/dev/shm/pb-demarrage";
static const int CC0 = 61;                         /* page START : CC 61 à 70, canal 2 */
static snd_seq_t *seq;
static int out_port, in_port, cap_c = -1, cap_p = -1;

static double uptime_s(void)
{
    double u = 1e9;
    FILE *f = fopen("/proc/uptime", "r");
    if (f) {
        if (fscanf(f, "%lf", &u) != 1) u = 1e9;
        fclose(f);
    }
    return u;
}

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static int find_captain(void)
{
    snd_seq_client_info_t *ci;
    snd_seq_port_info_t *pi;
    snd_seq_client_info_alloca(&ci);
    snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    while (snd_seq_query_next_client(seq, ci) >= 0) {
        if (strncmp(snd_seq_client_info_get_name(ci), "Feather RP2040", 14) != 0) continue;
        const int c = snd_seq_client_info_get_client(ci);
        snd_seq_port_info_set_client(pi, c);
        snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(seq, pi) >= 0) {
            const unsigned need = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_READ;
            if ((snd_seq_port_info_get_capability(pi) & need) == need) {
                cap_c = c;
                cap_p = snd_seq_port_info_get_port(pi);
                return 1;
            }
        }
    }
    return 0;
}

static void send_ev(snd_seq_event_t *ev)
{
    snd_seq_ev_set_source(ev, out_port);
    snd_seq_ev_set_dest(ev, cap_c, cap_p);
    snd_seq_ev_set_direct(ev);
    snd_seq_event_output_direct(seq, ev);
}

static void page(int n)                            /* canal 16, CC 20 = page */
{
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_controller(&ev, 15, 20, n);
    send_ev(&ev);
}

static void key(int k, unsigned rgb)               /* 3 DEL d'une touche (1 à 10), RVB 8 bits */
{
    unsigned char m[15] = {0xF0, 0x00, 0x04, 0x10, (unsigned char)k};
    for (int i = 0; i < 3; i++) {
        m[5 + 3 * i] = (rgb >> 16 & 0xFF) / 2;
        m[6 + 3 * i] = (rgb >> 8 & 0xFF) / 2;
        m[7 + 3 * i] = (rgb & 0xFF) / 2;
    }
    m[14] = 0xF7;
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_sysex(&ev, sizeof m, m);
    send_ev(&ev);
}

enum { ORANGE = 0xFF6E00, GREEN = 0x00FF00, BLUE = 0x0040FF, RED = 0xFF0000, OFF = 0 };

int main(int argc, char **argv)
{
    double window = 8.0;
    int lock = 0, pedal = 0, wifi = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--lock") && i + 1 < argc) lock = atoi(argv[++i]) != 0;
        else window = atof(argv[i]);
    }
    const int lock0 = lock;                            /* état actuel de la carte */
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) { seq = NULL; goto done; }
    snd_seq_set_client_name(seq, "pb_demarrage");
    out_port = snd_seq_create_simple_port(seq, "del", SND_SEQ_PORT_CAP_READ, SND_SEQ_PORT_TYPE_APPLICATION);
    in_port = snd_seq_create_simple_port(seq, "boutons", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                         SND_SEQ_PORT_TYPE_APPLICATION);
    {
        const double t0 = now_s();
        while (!find_captain()) {
            if (now_s() - t0 > 30) { fprintf(stderr, "pb_demarrage : Captain absent\n"); goto done; }
            usleep(500000);
        }
    }
    snd_seq_connect_from(seq, in_port, cap_c, cap_p);
    {
        FILE *f = fopen(FLAG, "w");
        if (f) fclose(f);
    }
    page(5);
    usleep(100000);
    fprintf(stderr, "pb_demarrage : fenêtre de %.0f s (bas : PiPedal seul ; haut droite : hotspot ; "
                    "haut gauche : carte %s)\n", window, lock ? "verrouillée" : "normale");
    {
        const double start = now_s();
        const char *m = getenv("PB_DEMARRAGE_MIN");
        const double min_up = m ? atof(m) : 20.0;
        double end = start + window;
        if (end < start + (min_up - uptime_s())) end = start + (min_up - uptime_s());
        int lit = -1, last_lock = -1, last_pedal = -1, last_wifi = -1;
        double resend = start + 0.5;
        int ready = 0;                                 /* un appui reçu de la page START : plus de renvoi */
        while (now_s() < end) {
            const int on = (int)((now_s() - start) * 4) % 2 == 0;   /* clignote 2 fois par seconde */
            if (!ready && now_s() >= resend) {                   /* Captain pas encore prêt au premier envoi */
                resend += 0.5;
                page(5);
                usleep(50000);
                lit = -1;
            }
            if (on != lit || pedal != last_pedal || wifi != last_wifi || lock != last_lock) {
                for (int k = 6; k <= 10; k++) key(k, pedal ? GREEN : on ? ORANGE : OFF);
                key(5, wifi || on ? BLUE : OFF);
                key(1, lock != lock0 || on ? (lock ? RED : GREEN) : OFF);   /* inchangé : clignote */
                lit = on; last_pedal = pedal; last_wifi = wifi; last_lock = lock;
            }
            snd_seq_event_t *in = NULL;
            while (snd_seq_event_input(seq, &in) >= 0 && in) {
                if (in->type == SND_SEQ_EVENT_CONTROLLER && in->data.control.channel == 1 &&
                    in->data.control.value > 0) {
                    const int k = (int)in->data.control.param - CC0 + 1;   /* touche 1 à 10 */
                    if (k >= 1 && k <= 10) {
                        if (!ready) fprintf(stderr, "pb_demarrage : premier appui à %.1f s du démarrage du Pi\n", uptime_s());
                        ready = 1;
                        if (end < now_s() + 3) end = now_s() + 3;   /* le temps de se raviser */
                    }
                    if (k >= 6 && k <= 10) pedal = !pedal;
                    else if (k == 5) wifi = !wifi;
                    else if (k == 1) lock = !lock;
                }
                in = NULL;
            }
            usleep(20000);
        }
    }
    for (int k = 1; k <= 10; k++) key(k, OFF);
    page(0);
    unlink(FLAG);
done:
    printf("CHOIX pedal=%d wifi=%d lock=%d\n", pedal, wifi, lock);
    if (seq) snd_seq_close(seq);
    return 0;
}
