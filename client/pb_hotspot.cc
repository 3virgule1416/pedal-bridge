/*
 * pb_hotspot : hotspot Wi-Fi de PiPedal, allumé ou éteint pour ce démarrage.
 *
 *   pb_hotspot on      mode « Always » (hotspot allumé)
 *   pb_hotspot off     mode « Never »
 *   pb_hotspot etat    affiche le mode
 *
 * Passe par le websocket de PiPedal, comme sa page web (pas de sudo : c'est
 * PiPedal qui applique, avec son service d'administration). Lit les réglages
 * actuels et ne change que le mode ; le mot de passe déjà enregistré dans
 * PiPedal est gardé (PiPedal le garde quand on n'en envoie pas). Refuse
 * d'allumer sans mot de passe enregistré (à faire une fois dans les réglages
 * Wi-Fi de PiPedal). Ne fait rien si le mode est déjà le bon.
 * Attend PiPedal jusqu'à 60 s (démarrage du Pi).
 */
#include "pipedal_ws.h"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

double now_s()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

/* Corps (2e élément) d'une réponse [ {tête}, corps ] ; la tête n'a pas d'accolades imbriquées. */
std::string body_of(const std::string &msg)
{
    const size_t a = msg.find("},");
    const size_t b = msg.rfind(']');
    return a == std::string::npos || b == std::string::npos || b <= a + 2 ? std::string() : msg.substr(a + 2, b - a - 2);
}

/* Attend la réponse replyTo = id. */
bool wait_reply(int fd, int id, std::string &body)
{
    const std::string tag = "\"reply\": " + std::to_string(id);
    for (int i = 0; i < 200; i++) {
        std::string msg;
        const int op = pipedal_ws_recv(fd, msg);
        if (op < 0 || op == 8) return false;
        if (std::getenv("PB_DEBUG")) std::fprintf(stderr, "<< %s\n", msg.substr(0, 400).c_str());
        if (msg.find(tag) != std::string::npos || msg.find("\"reply\":" + std::to_string(id)) != std::string::npos) { body = body_of(msg); return true; }
        if (msg.find("\"error\"") != std::string::npos && msg.find(std::to_string(id)) != std::string::npos) {
            std::fprintf(stderr, "pb_hotspot : PiPedal refuse : %s\n", msg.substr(0, 200).c_str());
            return false;
        }
    }
    return false;
}

/* Position de la valeur de "key" (après les deux-points et les espaces), ou npos. */
size_t value_pos(const std::string &j, const char *key)
{
    const std::string k = std::string("\"") + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return p;
    p += k.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == ':')) p++;
    return p;
}

int int_field(const std::string &j, const char *key, int def)
{
    const size_t p = value_pos(j, key);
    return p == std::string::npos ? def : std::atoi(j.c_str() + p);
}

bool bool_field(const std::string &j, const char *key)
{
    const size_t p = value_pos(j, key);
    return p != std::string::npos && j.compare(p, 4, "true") == 0;
}

bool set_field(std::string &j, const char *key, const std::string &value)
{
    const size_t v = value_pos(j, key);
    if (v == std::string::npos) return false;
    size_t e = v;
    while (e < j.size() && j[e] != ',' && j[e] != '}') e++;
    j.replace(v, e - v, value);
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    const std::string cmd = argc > 1 ? argv[1] : "etat";
    if (cmd != "on" && cmd != "off" && cmd != "etat") {
        std::fprintf(stderr, "usage : pb_hotspot on|off|etat\n");
        return 2;
    }
    const char *pe = std::getenv("PB_PIPEDAL_PORT");
    const int port = pe ? std::atoi(pe) : 80;
    int fd = -1;
    const double t0 = now_s();
    std::string err;
    while ((fd = pipedal_ws_open(port, err)) < 0) {
        if (now_s() - t0 > 60) { std::fprintf(stderr, "pb_hotspot : %s\n", err.c_str()); return 1; }
        sleep(2);
    }
    std::string s;
    if (!pipedal_ws_send(fd, "[{\"message\":\"getWifiConfigSettings\",\"replyTo\":1}]") || !wait_reply(fd, 1, s) || s.empty()) {
        std::fprintf(stderr, "pb_hotspot : réglages Wi-Fi de PiPedal non reçus\n");
        close(fd);
        return 1;
    }
    const int mode = int_field(s, "autoStartMode", -1);
    const bool saved = bool_field(s, "hasSavedPassword");
    if (cmd == "etat") {
        std::printf("hotspot : mode %d (%s)%s\n", mode, mode == 0 ? "Never" : mode == 4 ? "Always" : "automatique",
                    saved ? "" : " ; aucun mot de passe enregistré");
        close(fd);
        return 0;
    }
    const int want = cmd == "on" ? 4 : 0;
    if (mode == want) { std::printf("hotspot : déjà %s\n", want ? "allumé" : "éteint"); close(fd); return 0; }
    if (want && !saved) {
        std::fprintf(stderr, "pb_hotspot : aucun mot de passe de hotspot enregistré dans PiPedal (réglages Wi-Fi) : pas allumé\n");
        close(fd);
        return 3;
    }
    set_field(s, "autoStartMode", std::to_string(want));
    set_field(s, "enable", want ? "true" : "false");
    set_field(s, "hasPassword", "false");                  // pas de nouveau mot de passe : PiPedal garde l'ancien
    std::string r;
    const bool ok = pipedal_ws_send(fd, "[{\"message\":\"setWifiConfigSettings\",\"replyTo\":2}," + s + "]") &&
                    wait_reply(fd, 2, r);
    close(fd);
    std::printf("hotspot : %s%s\n", want ? "allumé (Always)" : "éteint (Never)", ok ? "" : " — pas de confirmation de PiPedal");
    return ok ? 0 : 1;
}
