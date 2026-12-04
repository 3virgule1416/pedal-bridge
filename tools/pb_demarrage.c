/*
 * pb_demarrage : fenêtre de choix au démarrage du Pi (service dls-session).
 *
 * Dès que le MIDI Captain est là, il passe sur sa page 5 « START » (canal 2,
 * CC 61 à 70 : rien n'y est lié dans PiPedal, les appuis ne déclenchent rien
 * ailleurs) pendant 18 s. Trois options indépendantes, chacune en bascule (un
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
 * avant que son programme soit prêt (environ 17 s) : il ignore alors ce qu'on
 * lui envoie. On le « pingue » : toutes les 0,5 s, page START puis un
 * relâchement simulé du bouton 2 (CC 2 = 3 sur le canal 16, commande externe
 * du firmware, §11.1 de sa spécification). Sur START, ce bouton répond CC 62
 * = 0 sur le canal 2 : le Captain est prêt et sur START, la fenêtre de 18 s
 * commence. Sur la page PEDAL, le relâchement n'envoie rien (ses boutons
 * n'ont qu'un message à l'appui) : PiPedal ne reçoit rien. Pas de réponse
 * après 60 s : CHOIX par défaut. Après chaque appui, il reste au moins 3 s
 * pour se raviser.
 *
 *   pb_demarrage [--lock 0|1] [secondes, défaut 18] | --fin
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

static int g_send_rc;                              /* résultat du dernier envoi (< 0 : refusé) */

static void send_ev(snd_seq_event_t *ev)
{
    snd_seq_ev_set_source(ev, out_port);
    snd_seq_ev_set_dest(ev, cap_c, cap_p);
    snd_seq_ev_set_direct(ev);
    g_send_rc = snd_seq_event_output_direct(seq, ev);
}

/* Abonnements dans les deux sens. Sortie : le noyau n'ouvre la sortie MIDI
 * du Captain que si quelqu'un y est abonné ; au démarrage du Pi, personne ne
 * l'est encore (pont, pb_leds) et les envois directs sont refusés. */
static void connect_captain(void)
{
    snd_seq_connect_from(seq, in_port, cap_c, cap_p);
    const int rc = snd_seq_connect_to(seq, out_port, cap_c, cap_p);
    if (rc < 0) fprintf(stderr, "pb_demarrage : abonnement vers le Captain refusé : %s\n", snd_strerror(rc));
}

static int open_seq(void)
{
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) { seq = NULL; return 0; }
    snd_seq_set_client_name(seq, "pb_demarrage");
    out_port = snd_seq_create_simple_port(seq, "del", SND_SEQ_PORT_CAP_READ, SND_SEQ_PORT_TYPE_APPLICATION);
    in_port = snd_seq_create_simple_port(seq, "boutons", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                         SND_SEQ_PORT_TYPE_APPLICATION);
    return 1;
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

/* Relâchement simulé du bouton 2 (commande externe : CC 2 = 3, canal 16). */
static void ping_key(void)
{
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_controller(&ev, 15, 2, 3);
    send_ev(&ev);
}

enum { ORANGE = 0xFF6E00, GREEN = 0x00FF00, BLUE = 0x0040FF, RED = 0xFF0000, OFF = 0 };

/* État de la fenêtre dans le drapeau, pour l'écran OLED (pb_display) :
 * etat=attente|fenetre|redemarre, carte actuelle et choisie, choix, temps. */
static void write_flag(const char *etat, int lock0, int lock, int wifi, int pedal, int left, int win)
{
    static char last[256];
    char s[256];
    snprintf(s, sizeof s, "etat=%s\nlock0=%d\nlock=%d\nwifi=%d\npedal=%d\nreste=%d\nfenetre=%d\n", etat, lock0, lock,
             wifi, pedal, left, win);
    if (!strcmp(s, last)) return;
    strcpy(last, s);
    FILE *f = fopen("/dev/shm/pb-demarrage.tmp", "w");
    if (!f) return;
    fputs(s, f);
    fclose(f);
    rename("/dev/shm/pb-demarrage.tmp", FLAG);
}

int main(int argc, char **argv)
{
    double window = 18.0;
    int lock = 0, pedal = 0, wifi = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fin")) {               /* redémarrage raté : Captain rendu à PEDAL */
            if (open_seq() && find_captain()) {
                connect_captain();
                for (int k = 1; k <= 10; k++) key(k, OFF);
                page(0);
                usleep(100000);
            }
            unlink(FLAG);
            if (seq) snd_seq_close(seq);
            return 0;
        }
        if (!strcmp(argv[i], "--lock") && i + 1 < argc) lock = atoi(argv[++i]) != 0;
        else window = atof(argv[i]);
    }
    const int lock0 = lock;                            /* état actuel de la carte */
    if (!open_seq()) goto done;
    {
        const double t0 = now_s();
        while (!find_captain()) {
            if (now_s() - t0 > 30) { fprintf(stderr, "pb_demarrage : Captain absent\n"); goto done; }
            usleep(500000);
        }
    }
    fprintf(stderr, "pb_demarrage : Captain vu (client %d:%d) à %.1f s du démarrage du Pi\n", cap_c, cap_p, uptime_s());
    connect_captain();
    write_flag("attente", lock0, lock, wifi, pedal, (int)window, (int)window);
    {
        /* Ping jusqu'à la réponse. Toutes les 10 s sans réponse : connexion
         * ALSA fermée et rouverte (au démarrage du Pi, celle ouverte trop tôt
         * peut ne plus rien faire passer). Le journal dit ce qui s'est passé. */
        const double t0 = now_s();
        int ready = 0, sent_err = 0, got = 0;
        double ping = 0, reopen = t0 + 10;
        while (!ready) {
            if (now_s() - t0 > 90) {
                fprintf(stderr, "pb_demarrage : le Captain ne répond pas (envois refusés : %d, messages reçus : %d)\n",
                        sent_err, got);
                if (seq) page(0);
                unlink(FLAG);
                goto done;
            }
            if (now_s() >= reopen) {
                reopen = now_s() + 10;
                fprintf(stderr, "pb_demarrage : pas de réponse à %.1f s du démarrage du Pi (envois refusés : %d, "
                                "messages reçus : %d) : connexion rouverte\n", uptime_s(), sent_err, got);
                if (seq) snd_seq_close(seq);
                seq = NULL;
                if (!open_seq() || !find_captain()) {
                    if (seq) { snd_seq_close(seq); seq = NULL; }
                    reopen = now_s() + 1;              /* nouvel essai bientôt */
                } else connect_captain();
            }
            if (!seq) { usleep(100000); continue; }
            if (now_s() >= ping) {
                ping = now_s() + 0.5;
                page(5);
                usleep(30000);
                ping_key();
                if (g_send_rc < 0 && sent_err++ == 0)
                    fprintf(stderr, "pb_demarrage : envoi refusé : %s\n", snd_strerror(g_send_rc));
            }
            snd_seq_event_t *in = NULL;
            while (snd_seq_event_input(seq, &in) >= 0 && in) {
                got++;
                if (in->type == SND_SEQ_EVENT_CONTROLLER && in->data.control.channel == 1 &&
                    (int)in->data.control.param >= CC0 && (int)in->data.control.param < CC0 + 10)
                    ready = 1;                         /* réponse de la page START */
                in = NULL;
            }
            usleep(20000);
        }
        fprintf(stderr, "pb_demarrage : Captain prêt après %.1f s (%.1f s depuis le démarrage du Pi ; envois refusés : %d)\n",
                now_s() - t0, uptime_s(), sent_err);
    }
    fprintf(stderr, "pb_demarrage : fenêtre de %.0f s (bas : PiPedal seul ; haut droite : hotspot ; "
                    "haut gauche : carte %s)\n", window, lock ? "verrouillée" : "normale");
    {
        const double start = now_s();
        double end = start + window;
        int lit = -1, last_lock = -1, last_pedal = -1, last_wifi = -1;
        /* Clignotement de plus en plus rapide : 1 fois par seconde au début,
         * 6 fois à la fin (selon le temps qui reste ; un appui redonne du temps). */
        double phase = 0, last_t = start;
        while (now_s() < end) {
            const double t = now_s();
            double left = (end - t) / window;
            if (left > 1) left = 1;
            if (left < 0) left = 0;
            phase += (t - last_t) * 2 * (1 + 5 * (1 - left));   /* 2 changements par clignotement */
            last_t = t;
            const int on = (int)phase % 2 == 0;
            write_flag("fenetre", lock0, lock, wifi, pedal, (int)(end - t + 0.999), (int)window);
            if (on != lit || pedal != last_pedal || wifi != last_wifi || lock != last_lock) {
                for (int k = 6; k <= 10; k++) key(k, pedal ? GREEN : on ? ORANGE : OFF);
                key(5, wifi || on ? BLUE : OFF);
                key(1, lock != lock0 || on ? (lock ? RED : GREEN) : OFF);   /* inchangé : clignote */
                lit = on; last_pedal = pedal; last_wifi = wifi; last_lock = lock;
            }
            snd_seq_event_t *in = NULL;
            while (snd_seq_event_input(seq, &in) >= 0 && in) {
                if (in->type == SND_SEQ_EVENT_CONTROLLER)
                    fprintf(stderr, "pb_demarrage : reçu CC %d = %d, canal %d (à %.1f s du démarrage du Pi)\n",
                            in->data.control.param, in->data.control.value, in->data.control.channel + 1, uptime_s());
                if (in->type == SND_SEQ_EVENT_CONTROLLER && in->data.control.channel == 1 &&
                    in->data.control.value > 0) {
                    const int k = (int)in->data.control.param - CC0 + 1;   /* touche 1 à 10 */
                    if (k >= 1 && k <= 10 && end < now_s() + 3) end = now_s() + 3;   /* le temps de se raviser */
                    if (k >= 6 && k <= 10) pedal = !pedal;
                    else if (k == 5) wifi = !wifi;
                    else if (k == 1) lock = !lock;
                }
                in = NULL;
            }
            usleep(20000);
        }
    }
    if (lock != lock0) {
        /* Carte à basculer : le Pi va redémarrer. Le Captain reste sur START,
         * bouton 1 fixe dans la nouvelle couleur, les autres éteints ; le
         * drapeau reste (pb_leds ne peint pas). Redémarrage raté :
         * dls-demarrage.sh lance pb_demarrage --fin. */
        for (int k = 2; k <= 10; k++) key(k, OFF);
        key(1, lock ? RED : GREEN);
        write_flag("redemarre", lock0, lock, wifi, pedal, 0, (int)window);
        usleep(100000);
        fprintf(stderr, "pb_demarrage : carte %s au prochain démarrage, Captain laissé sur START\n",
                lock ? "verrouillée" : "normale");
    } else {
        for (int k = 1; k <= 10; k++) key(k, OFF);
        page(0);
        unlink(FLAG);
    }
done:
    printf("CHOIX pedal=%d wifi=%d lock=%d\n", pedal, wifi, lock);
    if (seq) snd_seq_close(seq);
    return 0;
}
