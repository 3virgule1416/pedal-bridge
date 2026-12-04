/* pb_display : écran OLED du pédalier (docs/controle.md §11).
 *
 * Waveshare 2,42 po, SSD1309, 128 x 64, en SPI (/dev/spidev0.0) ; DC sur
 * GPIO 25, RST sur GPIO 27 (bloc RP1 du Pi 5 : le gpiochip à 54 lignes).
 *
 * Ce qu'il montre suit la page du Captain :
 *   PEDAL           preset et snapshot de PiPedal (/dev/shm/pb-ecran-pedal, pb_leds) ;
 *   DRUM, BROWSE,   Style > Type, Beat et kit, partie et variation, tempo,
 *   PARTS           temps de la mesure ;
 *   LOOP            les 4 boucles, la progression de la boucle choisie ;
 *   SAVES           le morceau choisi ;
 *   START           la fenêtre de démarrage.
 * L'état vient du pont (/dev/shm/pb-ecran, réécrit au moins toutes les
 * 0,5 s) ; pont absent : PEDAL. Un nom trop long pour la largeur passe en
 * plus petit, puis défile (début 2 s, glisse, fin 2 s, retour).
 *
 * Polices : Terminus de la console (/usr/share/consolefonts, licence OFL).
 * Aucune bibliothèque GPIO : l'interface du noyau (linux/gpio.h, v2).
 */
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

const int W = 128, H = 64;
const int PIN_DC = 25, PIN_RST = 27;
const char *FONT_DIR = "/usr/share/consolefonts/";

volatile std::sig_atomic_t g_stop = 0;
void on_sig(int) { g_stop = 1; }

double now_s()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stdout, fmt, ap);
    va_end(ap);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

/* ------------------------------------------------------------ polices ----- */
struct Font {
    int w = 0, h = 0, rb = 0, cs = 0;
    std::vector<uint8_t> glyphs;
    std::map<uint32_t, int> map;
    bool ok() const { return w > 0; }
    int width(const std::u32string &s) const { return (int)s.size() * w; }
};

bool font_load(Font &f, const char *name)
{
    const std::string path = std::string(FONT_DIR) + name;
    gzFile z = gzopen(path.c_str(), "rb");
    if (!z) return false;
    std::vector<uint8_t> d;
    uint8_t buf[8192];
    int n;
    while ((n = gzread(z, buf, sizeof buf)) > 0) d.insert(d.end(), buf, buf + n);
    gzclose(z);
    auto u32 = [&](size_t o) { return (uint32_t)d[o] | d[o + 1] << 8 | d[o + 2] << 16 | (uint32_t)d[o + 3] << 24; };
    if (d.size() > 32 && d[0] == 0x72 && d[1] == 0xb5 && d[2] == 0x4a && d[3] == 0x86) {
        const uint32_t hs = u32(8), flags = u32(12), count = u32(16), cs = u32(20);
        f.h = (int)u32(24);
        f.w = (int)u32(28);
        f.cs = (int)cs;
        if (d.size() < hs + (size_t)count * cs) return false;
        f.glyphs.assign(d.begin() + hs, d.begin() + hs + (size_t)count * cs);
        if (flags & 1) {                               // table Unicode : UTF-8, 0xFE séquence, 0xFF fin
            size_t p = hs + (size_t)count * cs;
            for (uint32_t g = 0; g < count && p < d.size(); g++) {
                bool seq = false;
                while (p < d.size() && d[p] != 0xFF) {
                    if (d[p] == 0xFE) { seq = true; p++; continue; }
                    uint32_t c = d[p];
                    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
                    c &= extra == 3 ? 0x07 : extra == 2 ? 0x0F : extra == 1 ? 0x1F : 0x7F;
                    p++;
                    for (int i = 0; i < extra && p < d.size(); i++, p++) c = c << 6 | (d[p] & 0x3F);
                    if (!seq) f.map.emplace(c, (int)g);
                }
                p++;
            }
        }
        if (f.map.empty()) for (uint32_t g = 0; g < count; g++) f.map[g] = (int)g;
    } else if (d.size() > 4 && d[0] == 0x36 && d[1] == 0x04) {
        const int mode = d[2], count = mode & 1 ? 512 : 256;
        f.h = f.cs = d[3];
        f.w = 8;
        if (d.size() < 4 + (size_t)count * f.cs) return false;
        f.glyphs.assign(d.begin() + 4, d.begin() + 4 + (size_t)count * f.cs);
        if (mode & 2) {
            size_t p = 4 + (size_t)count * f.cs;
            bool seq = false;
            for (int g = 0; g < count && p + 1 < d.size(); p += 2) {
                const uint32_t u = d[p] | d[p + 1] << 8;
                if (u == 0xFFFF) { g++; seq = false; }
                else if (u == 0xFFFE) seq = true;
                else if (!seq) f.map.emplace(u, g);
            }
        }
        if (f.map.empty()) for (int g = 0; g < count; g++) f.map[(uint32_t)g] = g;
    } else return false;
    f.rb = (f.w + 7) / 8;
    return true;
}

std::u32string utf8(const std::string &s)
{
    std::u32string r;
    for (size_t i = 0; i < s.size();) {
        uint32_t c = (uint8_t)s[i];
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        c &= extra == 3 ? 0x07 : extra == 2 ? 0x0F : extra == 1 ? 0x1F : 0x7F;
        i++;
        for (int k = 0; k < extra && i < s.size(); k++, i++) c = c << 6 | ((uint8_t)s[i] & 0x3F);
        r.push_back(c);
    }
    return r;
}

Font S, M, B;                                      // 6x12 (21 lettres), 8x16 (16), 10x20 (12)

/* ------------------------------------------------------------- dessin ----- */
struct Fb {
    uint8_t b[W * H / 8];
    Fb() { std::memset(b, 0, sizeof b); }
    void px(int x, int y, bool on = true)
    {
        if (x < 0 || x >= W || y < 0 || y >= H) return;
        uint8_t &v = b[(y / 8) * W + x];
        const uint8_t m = (uint8_t)(1u << (y % 8));
        v = on ? (uint8_t)(v | m) : (uint8_t)(v & ~m);
    }
    void rect(int x, int y, int w, int h, bool fill, bool on = true)
    {
        for (int yy = y; yy < y + h; yy++)
            for (int xx = x; xx < x + w; xx++)
                if (fill || yy == y || yy == y + h - 1 || xx == x || xx == x + w - 1) px(xx, yy, on);
    }
    void hline(int y) { rect(0, y, W, 1, true); }
    /* align : 'l', 'r' (x = bord droit), 'c' (x = milieu) ; clip : [c0, c1[. */
    void text(const Font &f, int x, int y, const std::u32string &s, bool on = true, char align = 'l', int c0 = 0, int c1 = W)
    {
        if (align == 'r') x -= f.width(s);
        else if (align == 'c') x -= f.width(s) / 2;
        for (char32_t ch : s) {
            if (x + f.w > c0 && x < c1) {
                auto it = f.map.find(ch);
                if (it == f.map.end()) it = f.map.find('?');
                const int g = it == f.map.end() ? 0 : it->second;
                const uint8_t *gl = f.glyphs.data() + (size_t)g * f.cs;
                for (int r = 0; r < f.h; r++)
                    for (int c = 0; c < f.w; c++)
                        if (gl[r * f.rb + c / 8] & (0x80 >> (c % 8)) && x + c >= c0 && x + c < c1) px(x + c, y + r, on);
            }
            x += f.w;
        }
    }
    void text(const Font &f, int x, int y, const std::string &s, bool on = true, char align = 'l')
    {
        text(f, x, y, utf8(s), on, align);
    }
    /* Petits chiffres 3 x 5 (et « / ») pour les places « 14/15 » : 4 points par
     * signe. y : haut d'une ligne de 12 (centrés). Rend la largeur. */
    int tiny(int x, int y, const std::string &s, char align = 'l')
    {
        static const uint16_t D[11] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7292, 0x7BEF, 0x7BCF, 0x12A4};
        const int w = (int)s.size() * 4 - 1;
        if (align == 'r') x -= w;
        for (char c : s) {
            const int i = c == '/' ? 10 : c >= '0' && c <= '9' ? c - '0' : -1;
            if (i >= 0)
                for (int r = 0; r < 5; r++)
                    for (int col = 0; col < 3; col++)
                        if (D[i] >> (14 - r * 3 - col) & 1) px(x + col, y + 4 + r);
            x += 4;
        }
        return w;
    }
};

/* Défilement d'un texte trop large : début 2 s, glisse à 20 points/s, fin 2 s,
 * retour. Chaque ligne (slot) repart au début quand son texte change. */
struct Scroll { std::u32string text; double t0 = 0; };
std::map<int, Scroll> g_scroll;

int scroll_off(int slot, const std::u32string &s, int over)
{
    Scroll &sc = g_scroll[slot];
    if (sc.text != s) { sc.text = s; sc.t0 = now_s(); }
    if (over <= 0) return 0;
    const double pause = 2.0, speed = 20.0, run = over / speed;
    double t = std::fmod(now_s() - sc.t0, 2 * (pause + run));
    if (t < pause) return 0;
    if (t < pause + run) return (int)((t - pause) * speed);
    if (t < 2 * pause + run) return over;
    return over - (int)((t - 2 * pause - run) * speed);
}

/* Une ligne qui défile si elle dépasse [x0, x1[. */
void line(Fb &fb, const Font &f, int slot, int x0, int x1, int y, const std::string &str, bool on = true)
{
    const std::u32string s = utf8(str);
    const int over = f.width(s) - (x1 - x0);
    fb.text(f, x0 - scroll_off(slot, s, over), y, s, on, 'l', x0, x1);
}

/* Un nom en gros : 10x20 s'il tient, sinon 8x16 (défile s'il dépasse encore).
 * y : haut de la zone de 20 points ; center : centré. */
void big(Fb &fb, int slot, int x0, int x1, int y, const std::string &str, bool center = false)
{
    const std::u32string s = utf8(str);
    const int room = x1 - x0;
    if (B.width(s) <= room) {
        fb.text(B, center ? (x0 + x1) / 2 : x0, y, s, true, center ? 'c' : 'l');
        return;
    }
    if (M.width(s) <= room) {
        fb.text(M, center ? (x0 + x1) / 2 : x0, y + 2, s, true, center ? 'c' : 'l');
        g_scroll.erase(slot);
        return;
    }
    line(fb, M, slot, x0, x1, y + 2, str);
}

/* ----------------------------------------------------------- l'écran ----- */
struct Oled {
    int spi = -1, gpio = -1;
    bool open_all()
    {
        /* Au démarrage du Pi, le SPI arrive un peu après nous : l'attendre (10 s au plus). */
        for (int i = 0; i < 500 && spi < 0; i++) {
            spi = ::open("/dev/spidev0.0", O_RDWR);
            if (spi < 0) usleep(20000);
        }
        if (spi < 0) { say("pb_display : /dev/spidev0.0 absent (dtparam=spi=on ?)"); return false; }
        uint8_t mode = SPI_MODE_0, bits = 8;
        uint32_t speed = 8000000;
        ioctl(spi, SPI_IOC_WR_MODE, &mode);
        ioctl(spi, SPI_IOC_WR_BITS_PER_WORD, &bits);
        ioctl(spi, SPI_IOC_WR_MAX_SPEED_HZ, &speed);
        for (int n = 0; n < 32 && gpio < 0; n++) {     // le bloc RP1 : 54 lignes
            char path[32];
            std::snprintf(path, sizeof path, "/dev/gpiochip%d", n);
            const int fd = ::open(path, O_RDWR);
            if (fd < 0) continue;
            gpiochip_info info{};
            if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 && info.lines == 54) {
                gpio_v2_line_request req{};
                req.offsets[0] = PIN_DC;
                req.offsets[1] = PIN_RST;
                req.num_lines = 2;
                std::snprintf(req.consumer, sizeof req.consumer, "pb_display");
                req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
                req.config.num_attrs = 1;
                req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
                req.config.attrs[0].attr.values = 2;   // DC bas, RST haut
                req.config.attrs[0].mask = 3;
                /* Occupées : un pb_display qui s'arrête les rend dans un instant. */
                for (int i = 0; i < 30 && gpio < 0; i++) {
                    if (ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &req) == 0) gpio = req.fd;
                    else usleep(100000);
                }
                if (gpio < 0) say("pb_display : GPIO %d et %d pris par un autre programme ?", PIN_DC, PIN_RST);
            }
            ::close(fd);
        }
        if (gpio < 0) { say("pb_display : pas de GPIO (gpiochip à 54 lignes)"); return false; }
        return true;
    }
    void pins(bool dc, bool rst)
    {
        gpio_v2_line_values v{};
        v.bits = (dc ? 1u : 0u) | (rst ? 2u : 0u);
        v.mask = 3;
        ioctl(gpio, GPIO_V2_LINE_SET_VALUES_IOCTL, &v);
    }
    void cmd(std::initializer_list<uint8_t> b)
    {
        pins(false, true);
        std::vector<uint8_t> v(b);
        if (::write(spi, v.data(), v.size()) < 0) {}
    }
    void init()
    {
        pins(false, false);
        usleep(10000);
        pins(false, true);
        usleep(10000);
        cmd({0xAE});                                   // éteint
        cmd({0xD5, 0xA0});                             // horloge
        cmd({0xA8, 0x3F});                             // 64 lignes
        cmd({0xD3, 0x00});
        cmd({0x40});
        cmd({0xA1});                                   // colonnes inversées
        cmd({0xC8});                                   // lignes inversées
        cmd({0xDA, 0x12});
        cmd({0x81, 0x80});                             // contraste
        cmd({0xD9, 0x22});
        cmd({0xDB, 0x34});
        cmd({0xA4});
        cmd({0xA6});
        cmd({0x20, 0x00});                             // adressage horizontal
        cmd({0xAF});                                   // allume
    }
    void show(const Fb &fb)
    {
        cmd({0x21, 0, W - 1});
        cmd({0x22, 0, H / 8 - 1});
        pins(true, true);
        if (::write(spi, fb.b, sizeof fb.b) < 0) {}
    }
    void off()
    {
        Fb blank;
        show(blank);
        cmd({0xAE});
    }
};

/* ------------------------------------------------------------- état ----- */
using KV = std::map<std::string, std::string>;

bool read_kv(const char *path, KV &kv, double *age = nullptr)
{
    kv.clear();
    FILE *f = std::fopen(path, "r");
    if (!f) return false;
    char buf[512];
    while (std::fgets(buf, sizeof buf, f)) {
        char *eq = std::strchr(buf, '=');
        if (!eq) continue;
        *eq = 0;
        std::string v(eq + 1);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back();
        kv[buf] = v;
    }
    if (age) {
        struct stat st;
        timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        *age = fstat(fileno(f), &st) == 0 ? (now.tv_sec - st.st_mtim.tv_sec) + (now.tv_nsec - st.st_mtim.tv_nsec) * 1e-9 : 99;
    }
    std::fclose(f);
    return true;
}

int num(const KV &kv, const char *k, int d = 0)
{
    const auto it = kv.find(k);
    return it == kv.end() || it->second.empty() ? d : std::atoi(it->second.c_str());
}

std::string str(const KV &kv, const char *k)
{
    const auto it = kv.find(k);
    return it == kv.end() ? std::string() : it->second;
}

std::string upper(std::string s)
{
    for (char &c : s) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    return s;
}

/* "Style/Type/Beat.h2song" -> morceaux. */
std::string rel_part(const std::string &rel, int i)
{
    std::string r = rel;
    if (r.size() > 7 && r.compare(r.size() - 7, 7, ".h2song") == 0) r.resize(r.size() - 7);
    size_t a = 0;
    for (int k = 0; k < i; k++) {
        a = r.find('/', a);
        if (a == std::string::npos) return "";
        a++;
    }
    if (i >= 2) return r.substr(a);                    // le Beat : tout le reste
    const size_t b = r.find('/', a);
    return r.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

const char *DOT = "\xC2\xB7";                      // ·

/* ------------------------------------------------------------ écrans ----- */
void screen_pedal(Fb &fb)
{
    KV p;
    const bool ok = read_kv("/dev/shm/pb-ecran-pedal", p);
    fb.text(S, 0, 0, "PEDAL");
    const std::u32string snap = utf8(str(p, "snap"));
    if (S.width(snap) <= W - 36) fb.text(S, W, 0, snap, true, 'r');   // à droite s'il tient
    else line(fb, S, 1, 36, W, 0, str(p, "snap"));
    fb.hline(13);
    /* Effet activé ou désactivé (bouton, page web) : son nom et ON / OFF, 1,5 s. */
    static int seen = -1;
    static double shown = -10;
    const int n = num(p, "msgn", 0);
    if (seen >= 0 && n != seen) shown = now_s();
    seen = n;
    if (now_s() - shown < 1.5) {
        big(fb, 3, 0, W, 17, str(p, "msg"), true);
        const bool on = num(p, "msgon");
        fb.rect(W / 2 - 26, 41, 52, 22, on);
        fb.text(B, W / 2, 42, on ? "ON" : "OFF", !on, 'c');
        return;
    }
    if (!ok || str(p, "preset").empty()) { fb.text(S, W / 2, 30, "PiPedal...", true, 'c'); return; }
    big(fb, 2, 0, W, 22, str(p, "preset"), true);
    if (num(p, "pn") > 0) {
        const std::string pos = std::to_string(num(p, "pi")) + "/" + std::to_string(num(p, "pn"));
        const int tw = 6 * S.w + 3 + (int)pos.size() * 4 - 1, x = (W - tw) / 2;
        fb.text(S, x, 52, "preset");
        fb.tiny(x + 6 * S.w + 3, 52, pos);
    }
}

/* Changement en attente : ligne du bas en négatif, « > CHORUS B : 2 mes. ». */
void next_bar_line(Fb &fb, const KV &k)
{
    fb.rect(0, 51, W, 13, true);
    const std::string s = "> " + upper(str(k, "next")) + " : " + std::to_string(num(k, "wait", 1)) + " mes.";
    const std::u32string u = utf8(s);
    const int over = S.width(u) - (W - 2);
    fb.text(S, 1 - scroll_off(15, u, over), 52, u, false, 'l', 1, W - 1);
}

void beat_boxes(Fb &fb, int bpb, int beat)
{
    bpb = std::max(1, std::min(bpb, 7));
    for (int i = 0; i < bpb; i++) fb.rect(W - (bpb - i) * 11 + 2, 53, 9, 10, i + 1 == beat);
}

void screen_drum(Fb &fb, const KV &k, int page)
{
    const std::string song = str(k, "song");
    if (!num(k, "drum") && song.empty()) {
        fb.text(S, 0, 0, page == 2 ? "BROWSE" : page == 3 ? "PARTS" : "DRUM");
        fb.hline(13);
        fb.text(S, W / 2, 26, "DLS Drum absent", true, 'c');
        fb.text(S, W / 2, 40, "du preset", true, 'c');
        return;
    }
    line(fb, S, 10, 0, W, 0, rel_part(song, 0) + " > " + rel_part(song, 1));
    const std::string kit = str(k, "kit");
    line(fb, S, 11, 0, W, 12, rel_part(song, 2) + (kit.empty() ? "" : std::string(" ") + DOT + " " + kit));
    fb.hline(25);
    static const char *PSEL[8] = {"Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "", "", "Outro"};
    const int ps = num(k, "psel", -1);
    std::string part = page == 3 && ps >= 0 && ps < 8 ? PSEL[ps] : str(k, "part");
    const std::string var = page == 3 ? "" : str(k, "var");
    if (part.empty()) part = "-";
    big(fb, 12, 0, var.empty() ? W : W - 14, 28, upper(part));
    if (!var.empty()) fb.text(B, W, 28, var, true, 'r');
    const std::string next = str(k, "next");
    if (page == 3) {                                   // PARTS : valeur choisie, sa place sur combien
        const int n = num(k, "pn"), at = num(k, "pat");
        const std::string pos = n > 0 ? std::to_string(at) + "/" + std::to_string(n) : "";
        const int pw = fb.tiny(W, 52, pos, 'r');
        line(fb, S, 14, 0, W - pw - 4, 52, str(k, "pval"));
        return;
    }
    if (!next.empty()) { next_bar_line(fb, k); return; }
    fb.text(S, 0, 52, std::to_string(num(k, "bpm")) + " BPM " + std::to_string(num(k, "bpb", 4)) + "/4");
    beat_boxes(fb, num(k, "bpb", 4), num(k, "beat"));
}

/* BROWSE : Style, Type, Beat avec leur place (comme PARTS), le kit ; en bas, la démo. */
void screen_browse(Fb &fb, const KV &k)
{
    fb.text(S, 0, 0, "BROWSE");
    const std::u32string kit = utf8(str(k, "kit"));
    if (S.width(kit) <= W - 42) fb.text(S, W, 0, kit, true, 'r');
    else line(fb, S, 40, 42, W, 0, str(k, "kit"));
    fb.hline(13);
    const std::string song = str(k, "song");
    if (song.empty()) { fb.text(S, W / 2, 30, "DLS Drum absent", true, 'c'); return; }
    int p[6] = {0, 0, 0, 0, 0, 0};
    std::sscanf(str(k, "bpos").c_str(), "%d,%d,%d,%d,%d,%d", &p[0], &p[1], &p[2], &p[3], &p[4], &p[5]);
    static const char *LABEL[3] = {"Style", "Type", "Beat"};
    for (int i = 0; i < 3; i++) {
        const int y = 15 + i * 12;
        fb.text(S, 0, y, LABEL[i]);
        const std::string pos = p[2 * i + 1] > 0 ? std::to_string(p[2 * i]) + "/" + std::to_string(p[2 * i + 1]) : "";
        const int pw = fb.tiny(W, y, pos, 'r');
        line(fb, S, 41 + i, 32, W - pw - 3, y, rel_part(song, i));
    }
    fb.hline(51);
    /* Sans boucles : la démo ; avec : la partie en cours, sous les boucles. */
    const bool loops = num(k, "loops");
    std::string part = str(k, "part");
    if (part.empty()) part = "-";
    else if (!str(k, "var").empty() && str(k, "var") != "-") part += " " + str(k, "var");
    const std::string right = loops ? "boucles" : num(k, "metro") ? "métro" : "";
    const int rw = S.width(utf8(right));
    if (num(k, "play")) line(fb, S, 44, 0, W - rw - 4, 53, (loops ? "" : "démo : ") + part);
    else line(fb, S, 44, 0, W - rw - 4, 53, loops ? "Play : " + part : "Play : démo");
    if (!right.empty()) fb.text(S, W, 53, right, true, 'r');
}

void screen_loop(Fb &fb, const KV &k)
{
    const std::string part = str(k, "part");
    line(fb, S, 20, 0, 70, 0, upper(part.empty() ? "LOOP" : part));
    const int llen = num(k, "llen"), lpos = num(k, "lpos"), bpb = std::max(1, num(k, "bpb", 4));
    if (llen > 0 && num(k, "play")) {
        const int bars = std::max(1, llen / bpb), bar = std::min(bars, (int)(lpos / 1000.0 * llen) / bpb + 1);
        const int pw = fb.tiny(W, 0, std::to_string(bar) + "/" + std::to_string(bars), 'r');
        fb.text(S, W - pw - 3, 0, "mes.", true, 'r');
    }
    fb.hline(13);
    const int sel = num(k, "sel", 1);
    const bool blink = std::fmod(now_s(), 0.5) < 0.25;
    static const char *WORD[] = {"?", "-", "att.", "REC", "DUB", "joue", "mute", "pause", "..."};
    static const char *PART[] = {"Ver", "Pre", "Cho", "Bri"};   // boucle 1 Verse … 4 Bridge
    int pa[4] = {2, 2, 2, 2};                          // 2 jouée, 1 None (sautée), 0 absente du beat
    std::sscanf(str(k, "pa").c_str(), "%d,%d,%d,%d", &pa[0], &pa[1], &pa[2], &pa[3]);
    for (int i = 0; i < 4; i++) {
        char key[3] = {'l', (char)('1' + i), 0};
        const std::string v = str(k, key);
        const int st = std::atoi(v.c_str());
        const size_t c = v.find(',');
        const int bars = c == std::string::npos ? 0 : std::atoi(v.c_str() + c + 1);
        const bool on = i + 1 == sel, active = pa[i] == 2;
        const int x = i * 32;
        if (active) fb.rect(x, 15, 31, 27, on);
        else {                                         // partie sautée ou absente : cadre pointillé
            if (on) fb.rect(x, 15, 31, 27, true);
            for (int p = 0; p < 31; p += 2) { fb.px(x + p, 15, !on); fb.px(x + p, 41, !on); }
            for (int p = 0; p < 27; p += 2) { fb.px(x, 15 + p, !on); fb.px(x + 30, 15 + p, !on); }
        }
        fb.text(S, x + 2, 16, PART[i], !on);
        if (bars > 0) {                                // longueur en mesures, petits chiffres
            const std::string b = std::to_string(bars);
            const int bw = (int)b.size() * 4 - 1;
            for (int yy = 19; yy < 26; yy++)           // fond pour les chiffres
                for (int xx = x + 28 - bw; xx <= x + 29; xx++) fb.px(xx, yy, on);
            Fb tmp;
            tmp.tiny(0, 0, b);
            for (int yy = 0; yy < 12; yy++)
                for (int xx = 0; xx < bw; xx++)
                    if (tmp.b[(yy / 8) * W + xx] >> (yy % 8) & 1) fb.px(x + 29 - bw + xx, 16 + yy, !on);
        }
        const char *word = !active ? (pa[i] == 1 ? "off" : "abs.") : st >= 0 && st <= 8 ? WORD[st] : "?";
        if (st != 2 || blink) fb.text(S, x + 16, 28, word, !on, 'c');
    }
    fb.rect(0, 44, W, 6, false);
    if (llen > 0) {
        fb.rect(0, 44, lpos * W / 1000, 6, true);
        for (int b = bpb; b < llen; b += bpb) {        // repères de mesure
            const int x = b * W / llen;
            fb.px(x, 44, false);
            fb.px(x, 49, false);
            fb.px(x, 45, true);
            fb.px(x, 48, true);
        }
    }
    if (!str(k, "next").empty()) { next_bar_line(fb, k); return; }
    fb.text(S, 0, 52, std::to_string(num(k, "bpm")) + " BPM");
    char key[3] = {'l', (char)('0' + sel), 0};
    std::string right;
    if (num(k, "warn")) right = "refusé";
    else if (sel >= 1 && sel <= 4 && std::atoi(str(k, key).c_str()) == 2) right = "attente";
    else if (num(k, "loopsoff")) right = "boucles off";
    else if (num(k, "drumoff")) right = "batt. off";
    if (!right.empty()) fb.text(S, W, 52, right, true, 'r');
}

void screen_saves(Fb &fb, const KV &k)
{
    fb.text(S, 0, 0, "SAVES");
    if (num(k, "mn") > 0) fb.tiny(W, 0, std::to_string(num(k, "mi")) + "/" + std::to_string(num(k, "mn")), 'r');
    fb.hline(13);
    if (!num(k, "drum")) {
        fb.text(S, W / 2, 26, "DLS Drum absent", true, 'c');
        fb.text(S, W / 2, 40, "du preset", true, 'c');
        return;
    }
    const std::string nom = str(k, "mnom");
    big(fb, 30, 0, W, 17, nom.empty() ? "aucun" : nom);
    std::string song = str(k, "msong");
    if (song.size() > 7 && song.compare(song.size() - 7, 7, ".h2song") == 0) song.resize(song.size() - 7);
    line(fb, S, 31, 0, W, 39, song);
    std::string st;
    if (num(k, "warn")) st = "refusé";
    else {
        if (num(k, "mcharge")) st = "chargé";
        if (num(k, "mdirty")) st += (st.empty() ? "" : std::string(" ") + DOT + " ") + "modifié";
    }
    fb.text(S, 0, 52, st);
}

/* ------------------------------------------------- animation de départ ---
 * Éclair, deux électriques croisées, le crâne, puis DAVIS et « PEDALBOARD
 * SYSTEM » (aperçu validé : oled_animation_demarrage_v4). Dessin vectoriel
 * sur une grille 4 x 4 fois plus fine ; un point s'allume s'il est couvert à
 * plus de 43 % (comme le canevas du navigateur seuillé à 110/255). */
struct Canvas {
    static const int SS = 4, SW = W * SS, SH = H * SS;
    std::vector<uint8_t> sm = std::vector<uint8_t>(SW * SH);
    double m[6] = {1, 0, 0, 1, 0, 0};                  // x' = m0 x + m2 y + m4 ; y' = m1 x + m3 y + m5
    std::vector<std::array<double, 6>> stack;
    std::vector<std::vector<std::pair<double, double>>> path;
    double cx = 0, cy = 0;
    bool white = true;
    void clear() { std::fill(sm.begin(), sm.end(), 0); }
    void save() { std::array<double, 6> a; std::copy(m, m + 6, a.begin()); stack.push_back(a); }
    void restore() { std::copy(stack.back().begin(), stack.back().end(), m); stack.pop_back(); }
    void translate(double x, double y) { m[4] += m[0] * x + m[2] * y; m[5] += m[1] * x + m[3] * y; }
    void rotate(double a)
    {
        const double c = std::cos(a), s = std::sin(a);
        const double a0 = m[0] * c + m[2] * s, a1 = m[1] * c + m[3] * s;
        const double a2 = -m[0] * s + m[2] * c, a3 = -m[1] * s + m[3] * c;
        m[0] = a0; m[1] = a1; m[2] = a2; m[3] = a3;
    }
    void scale(double sx, double sy) { m[0] *= sx; m[1] *= sx; m[2] *= sy; m[3] *= sy; }
    std::pair<double, double> tr(double x, double y) const
    {
        return {(m[0] * x + m[2] * y + m[4]) * SS, (m[1] * x + m[3] * y + m[5]) * SS};
    }
    void begin() { path.clear(); }
    void moveTo(double x, double y) { path.push_back({tr(x, y)}); cx = x; cy = y; }
    void lineTo(double x, double y) { if (path.empty()) path.push_back({}); path.back().push_back(tr(x, y)); cx = x; cy = y; }
    void quadTo(double qx, double qy, double x, double y)
    {
        const double x0 = cx, y0 = cy;
        for (int i = 1; i <= 8; i++) {
            const double t = i / 8.0, u = 1 - t;
            lineTo(u * u * x0 + 2 * u * t * qx + t * t * x, u * u * y0 + 2 * u * t * qy + t * t * y);
        }
    }
    void circle(double x, double y, double r)
    {
        for (int i = 0; i < 32; i++) {
            const double a = i * 2 * M_PI / 32;
            if (i == 0) moveTo(x + r * std::cos(a), y + r * std::sin(a));
            else lineTo(x + r * std::cos(a), y + r * std::sin(a));
        }
    }
    void fill(bool evenodd = false)
    {
        struct X { double x; int w; };
        std::vector<X> xs;
        for (int j = 0; j < SH; j++) {
            const double yc = j + 0.5;
            xs.clear();
            for (const auto &p : path) {
                const size_t n = p.size();
                for (size_t i = 0; i < n; i++) {
                    const auto &a = p[i], &b = p[(i + 1) % n];
                    if ((a.second <= yc && b.second > yc) || (b.second <= yc && a.second > yc))
                        xs.push_back({a.first + (yc - a.second) * (b.first - a.first) / (b.second - a.second),
                                      b.second > a.second ? 1 : -1});
                }
            }
            if (xs.size() < 2) continue;
            std::sort(xs.begin(), xs.end(), [](const X &l, const X &r) { return l.x < r.x; });
            int wind = 0;
            for (size_t k = 0; k + 1 < xs.size(); k++) {
                wind += evenodd ? 1 : xs[k].w;
                const bool in = evenodd ? (wind & 1) : wind != 0;
                if (!in) continue;
                int i0 = (int)std::ceil(xs[k].x - 0.5), i1 = (int)std::ceil(xs[k + 1].x - 0.5);
                i0 = std::max(i0, 0);
                i1 = std::min(i1, SW);
                for (int i = i0; i < i1; i++) sm[j * SW + i] = white;
            }
        }
        path.clear();
    }
    void rect(double x, double y, double w, double h)
    {
        begin();
        moveTo(x, y); lineTo(x + w, y); lineTo(x + w, y + h); lineTo(x, y + h);
        fill();
    }
    /* Trait de 2 points (l'éclair) : un quadrilatère par segment, un rond à chaque coude. */
    void stroke2(const std::vector<std::pair<double, double>> &pts)
    {
        for (size_t i = 0; i + 1 < pts.size(); i++) {
            const double x0 = pts[i].first, y0 = pts[i].second, x1 = pts[i + 1].first, y1 = pts[i + 1].second;
            const double l = std::hypot(x1 - x0, y1 - y0);
            if (l < 1e-6) continue;
            const double nx = -(y1 - y0) / l, ny = (x1 - x0) / l;
            begin();
            moveTo(x0 + nx, y0 + ny); lineTo(x1 + nx, y1 + ny); lineTo(x1 - nx, y1 - ny); lineTo(x0 - nx, y0 - ny);
            fill();
            begin();
            circle(x1, y1, 1);
            fill();
        }
    }
    void to_bits(std::vector<uint8_t> &bits) const
    {
        bits.assign(W * H, 0);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int n = 0;
                for (int a = 0; a < SS; a++)
                    for (int b = 0; b < SS; b++) n += sm[(y * SS + a) * SW + x * SS + b];
                bits[y * W + x] = n >= 7;
            }
    }
};

namespace anim {

const char *F5[][8] = {                            // police 5 x 7 du sous-titre
    {"P", "11110", "10001", "10001", "11110", "10000", "10000", "10000"},
    {"E", "11111", "10000", "10000", "11110", "10000", "10000", "11111"},
    {"D", "11110", "10001", "10001", "10001", "10001", "10001", "11110"},
    {"A", "01110", "10001", "10001", "11111", "10001", "10001", "10001"},
    {"L", "10000", "10000", "10000", "10000", "10000", "10000", "11111"},
    {"B", "11110", "10001", "10001", "11110", "10001", "10001", "11110"},
    {"O", "01110", "10001", "10001", "10001", "10001", "10001", "01110"},
    {"R", "11110", "10001", "10001", "11110", "10100", "10010", "10001"},
    {"S", "01111", "10000", "10000", "01110", "00001", "00001", "11110"},
    {"Y", "10001", "10001", "01010", "00100", "00100", "00100", "00100"},
    {"T", "11111", "00100", "00100", "00100", "00100", "00100", "00100"},
    {"M", "10001", "11011", "10101", "10101", "10001", "10001", "10001"},
};

const char *SKULL[] = {
    "...........############...........", "........##################........", "......######################......",
    ".....########################.....", "....##########################....", "...############################...",
    "...############################...", "..##############################..", "..##############################..",
    "..##############################..", "..##############################..", "..#####........####........#####..",
    "..####..........##..........####..", "..###...........##...........###..", "..###...........##...........###..",
    "..###...........##...........###..", "..####.........####.........####..", "...####.......######.......####...",
    "...############....############...", "....###########....###########....", "....############..############....",
    ".....########################.....", "......######################......", ".......####################.......",
    ".......##.##.##.##.##.##.##.......", ".......##.##.##.##.##.##.##.......", "........#.##.##.##.##.##.#........",
    ".........################.........", "..........##############.........."};

using Poly = std::vector<std::pair<double, double>>;
struct Letter { std::vector<Poly> p, sp; };

const std::map<char, Letter> &letters()
{
    static const std::map<char, Letter> L = {
        {'D', {{{{0, 0}, {13, 0}, {20, 7}, {20, 23}, {13, 30}, {0, 30}}, {{6, 6}, {11, 6}, {14, 9}, {14, 21}, {11, 24}, {6, 24}}},
               {{{0, 0}, {-3, -4}, {5, 0}}, {{0, 30}, {-3, 34}, {5, 30}}}}},
        {'A', {{{{0, 30}, {8, 0}, {12, 0}, {20, 30}, {14, 30}, {12.5, 23}, {7.5, 23}, {6, 30}}, {{8.5, 18}, {10, 10}, {11.5, 18}}},
               {{{8, 0}, {10, -5}, {12, 0}}, {{0, 30}, {-3, 34}, {4, 30}}, {{20, 30}, {23, 34}, {16, 30}}}}},
        {'V', {{{{0, 0}, {6, 0}, {10, 21}, {14, 0}, {20, 0}, {13, 30}, {7, 30}}},
               {{{0, 0}, {-2, -4}, {5, 0}}, {{15, 0}, {22, -4}, {20, 0}}}}},
        {'I', {{{{1, 0}, {19, 0}, {14, 5}, {14, 25}, {19, 30}, {1, 30}, {6, 25}, {6, 5}}}, {}}},
        {'S', {{{{4, 0}, {20, 0}, {20, 6}, {7, 6}, {7, 12}, {16, 12}, {20, 16}, {20, 26}, {16, 30}, {0, 30}, {0, 24}, {14, 24},
                 {14, 18}, {4, 18}, {0, 14}, {0, 4}}},
               {{{16, 0}, {24, -4}, {20, 5}}, {{0, 26}, {-4, 34}, {4, 30}}}}},
    };
    return L;
}

const double SKEW = 0.25;
const double TG = 460, TK = 1500, T2 = 2700, T_END = 5900, FADE = 500;
const std::vector<std::pair<double, double>> BOLT = {{98, 0}, {86, 17}, {93, 19}, {75, 39}, {83, 41}, {63, 64}};
const char *SUB = "PEDALBOARD SYSTEM";

void poly(Canvas &c, const Poly &pts, double x, double y)
{
    for (size_t i = 0; i < pts.size(); i++) {
        const double px = x + pts[i].first + (30 - pts[i].second) * SKEW, py = y + pts[i].second;
        if (i == 0) c.moveTo(px, py);
        else c.lineTo(px, py);
    }
}

void letter(Canvas &c, char ch, double x, double y)
{
    const Letter &l = letters().at(ch);
    c.begin();
    for (const Poly &q : l.p) poly(c, q, x, y);
    c.fill(true);
    for (const Poly &q : l.sp) { c.begin(); poly(c, q, x, y); c.fill(); }
}

void glyph(Canvas &c, char ch, int x, int y)
{
    for (const auto &g : F5)
        if (g[0][0] == ch)
            for (int r = 0; r < 7; r++)
                for (int k = 0; k < 5; k++)
                    if (g[r + 1][k] == '1') c.rect(x + k, y + r, 1, 1);
}

/* Électrique style Strat : centre du corps en (bx, by), angle a (0 = manche
 * vers le haut), mir = -1 : en miroir. */
void guitar(Canvas &c, double bx, double by, double a, double mir)
{
    c.save();
    c.translate(bx, by);
    c.rotate(a);
    c.scale(mir, 1);
    c.white = true;
    c.begin();
    c.moveTo(-3, -11);
    c.quadTo(-6, -23, -9.5, -20); c.quadTo(-12.5, -15, -10, -8);
    c.quadTo(-15.5, -2, -13.5, 7); c.quadTo(-10.5, 15.5, 0, 15.5);
    c.quadTo(10.5, 15.5, 13.5, 7); c.quadTo(15.5, -2, 10.5, -6);
    c.quadTo(12.5, -12, 7.5, -16); c.quadTo(4, -17, 3, -11);
    c.fill();
    c.rect(-1.8, -60, 3.6, 52);
    c.begin();
    c.moveTo(-1.8, -60); c.lineTo(-2.6, -71); c.lineTo(0.5, -74); c.lineTo(4.2, -71); c.lineTo(4.4, -66); c.lineTo(1.8, -60);
    c.fill();
    for (double y : {-62.0, -65.5, -69.0}) c.rect(-4.6, y, 2.2, 1.6);
    c.white = false;
    for (double y : {-6.0, -1.5, 3.0}) c.rect(-5, y, 10, 1.6);
    c.rect(-4, 8, 8, 1.6);
    c.rect(7.5, 6, 2, 2);
    c.rect(5.5, 10, 2, 2);
    for (double y = -16; y > -58; y -= 6) c.rect(-1.8, y, 3.6, 0.9);
    c.white = true;
    c.restore();
}

uint32_t g_seed = 7;
double rnd()
{
    g_seed = (g_seed * 1103515245u + 12345u) & 0x7fffffffu;
    return g_seed / (double)0x7fffffff;
}

/* Image de l'animation au temps t (ms). Rend aussi le contraste voulu (fondu). */
void frame(Canvas &c, Fb &fb, double t, int &contrast)
{
    g_seed = 7 + (uint32_t)(t / 50);
    c.clear();
    c.white = true;
    bool invert = false;
    int dx = 0;
    double skull_y = 1e9;
    bool eyes = false;
    auto shake = [&](double since) { if (since > 0 && since < 90) dx = ((long)(t / 30) % 2) ? 1 : -1; };
    if (t < 320) {                                     // l'éclair descend
        const double seg = t / 320 * (BOLT.size() - 1);
        std::vector<std::pair<double, double>> pts = {BOLT[0]};
        for (size_t i = 1; i < BOLT.size(); i++) {
            if (i <= seg) pts.push_back(BOLT[i]);
            else {
                const double f = seg - (i - 1);
                if (f > 0) pts.push_back({BOLT[i - 1].first + (BOLT[i].first - BOLT[i - 1].first) * f,
                                          BOLT[i - 1].second + (BOLT[i].second - BOLT[i - 1].second) * f});
                break;
            }
        }
        c.stroke2(pts);
    } else if (t < 440) {                              // flash
        invert = true;
        c.stroke2(BOLT);
    }
    if (t >= TG && t < TK) {                           // les guitares glissent des coins et se croisent
        const double p = std::min(1.0, (t - TG) / 450), e = 1 - (1 - p) * (1 - p), A = 1.0, d = 70 * (1 - e);
        guitar(c, 22 - d * std::sin(A), 47 + d * std::cos(A), A, 1);
        guitar(c, 106 + d * std::sin(A), 47 + d * std::cos(A), -A, -1);
        shake(t - TG - 450);
    }
    if (t >= TK && t < TK + 110) invert = true;        // flash : les guitares s'en vont
    if (t >= TK + 60 && t < T2 - 150) {                // le crâne tombe
        const double q = std::min(1.0, (t - TK - 60) / 120);
        skull_y = 4 - 40 * (1 - q) * (1 - q);
        shake(t - TK - 60 - 120);
        eyes = (t > TK + 400 && t < TK + 550) || (t > TK + 700 && t < TK + 850) || (t > TK + 950 && t < T2);
    }
    const char *davis = "DAVIS";
    for (int i = 0; i < 5; i++) {                      // DAVIS, lettre par lettre
        const double st = T2 + i * 150;
        if (t < st) continue;
        const double p = std::min(1.0, (t - st) / 110);
        letter(c, davis[i], 3 + i * 23, 6 - 26 * (1 - p) * (1 - p));
        shake(t - st - 110);
    }
    const double TB = T2 + 850, TS = TB + 400;
    if (t > TB) {                                      // la lame
        const double p = std::min(1.0, (t - TB) / 350), hw = 58 * p;
        c.rect(64 - hw, 41, 2 * hw, 1);
        if (p > 0.3) { c.begin(); c.moveTo(64, 37); c.lineTo(68, 41); c.lineTo(64, 45); c.lineTo(60, 41); c.fill(); }
        if (p >= 1) {
            c.begin(); c.moveTo(3, 41); c.lineTo(9, 39); c.lineTo(9, 43); c.fill();
            c.begin(); c.moveTo(125, 41); c.lineTo(119, 39); c.lineTo(119, 43); c.fill();
        }
    }
    const int nsub = (int)std::strlen(SUB);
    if (t > TS) {                                      // « PEDALBOARD SYSTEM » s'écrit
        const double p = std::min(1.0, (t - TS) / 650);
        const int n = (int)(nsub * p), x0 = (int)std::lround((W - (nsub * 6 - 1)) / 2.0);
        for (int i = 0; i < nsub; i++) {
            if (i < n) glyph(c, SUB[i], x0 + i * 6, 52);
            else if (i == n && p < 1)
                for (int r = 0; r < 7; r++)
                    for (int k = 0; k < 5; k++)
                        if (rnd() < 0.5) c.rect(x0 + i * 6 + k, 52 + r, 1, 1);
        }
    }
    std::vector<uint8_t> bits;
    c.to_bits(bits);
    auto set = [&](int x, int y, int v) { if (x >= 0 && x < W && y >= 0 && y < H) bits[y * W + x] = (uint8_t)v; };
    if (skull_y < 1e8) {
        const int Zs = 2, sx = (W - 34 * Zs) / 2, sy = (int)std::lround(skull_y);
        for (int r = 0; r < 29; r++)
            for (int k = 0; k < 34; k++)
                if (SKULL[r][k] == '#')
                    for (int a = 0; a < Zs; a++)
                        for (int b = 0; b < Zs; b++) set(sx + k * Zs + b, sy + r * Zs + a, 1);
        if (eyes)
            for (double ex : {9.5, 24.0})
                for (int a = -3; a < 4; a++)
                    for (int b = -3; b < 4; b++)
                        if (a * a + b * b <= 6) set((int)std::lround(sx + ex * Zs + b), sy + 14 * Zs + a, 1);
    }
    if (invert) for (auto &v : bits) v ^= 1;
    const bool big_glitch = t > T2 - 200 && t < T2;
    const bool glitch = big_glitch || (t > T2 + 1850 && t < T2 + 1940) || (t > T2 + 2470 && t < T2 + 2530) ||
                        (t > TS && t < TS + 650 && rnd() < 0.25);
    if (glitch)                                        // coupure de signal : une tranche décalée
        for (int g = 0; g < (big_glitch ? 4 : 1); g++) {
            const int y0 = (int)(rnd() * 56), h = 3 + (int)(rnd() * 10);
            const int sh = (rnd() < 0.5 ? -1 : 1) * (3 + (int)(rnd() * 10));
            std::vector<uint8_t> nb = bits;
            for (int y = y0; y < std::min(H, y0 + h); y++)
                for (int x = 0; x < W; x++) {
                    const int sx = x - sh;
                    nb[y * W + x] = sx >= 0 && sx < W ? bits[y * W + sx] : 0;
                }
            bits.swap(nb);
        }
    if ((t > TG + 500 && t < T2 - 200) || (t > TS + 650 && t < T_END))   // étincelles
        for (int k = 0; k < 3; k++) {
            const int x = (int)(rnd() * W), y = (int)(rnd() * (t < T2 ? 64 : 38));
            if (rnd() < 0.5) set(x, y, 1);
        }
    contrast = t > T_END ? (int)std::max(0.0, 0x80 * (1 - (t - T_END) / FADE)) : 0x80;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (bits[y * W + x]) fb.px(x + dx, y);
}

} // namespace anim

/* --------------------------------------------------- démarrage du Pi ---
 * --demarrage (service au démarrage) : l'animation, puis la fenêtre START
 * (/dev/shm/pb-demarrage, écrit par pb_demarrage), puis le démarrage de la
 * session pas à pas, puis DAVIS une fois tout prêt, puis les pages normales. */
enum class Boot { Off, Intro, Wait, Logo };
Boot g_boot = Boot::Off;
double g_boot_t0 = 0, g_phase_t0 = 0;

bool proc_running(std::initializer_list<const char *> names)
{
    static std::map<std::string, std::pair<double, bool>> cache;
    std::string key;
    for (const char *n : names) key += n, key += ',';
    auto &c = cache[key];
    if (now_s() - c.first < 0.5) return c.second;
    c.first = now_s();
    c.second = false;
    if (DIR *d = opendir("/proc")) {
        while (dirent *e = readdir(d)) {
            if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
            char path[300], comm[64] = "";
            std::snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
            FILE *f = std::fopen(path, "r");
            if (!f) continue;
            if (std::fgets(comm, sizeof comm, f)) comm[std::strcspn(comm, "\n")] = 0;
            std::fclose(f);
            for (const char *n : names) if (std::strcmp(comm, n) == 0) c.second = true;
            if (c.second) break;
        }
        closedir(d);
    }
    return c.second;
}

void screen_start_window(Fb &fb, const KV &d)
{
    fb.text(S, 0, 0, "DÉMARRAGE");
    const std::string etat = str(d, "etat");
    const int left = num(d, "reste"), win = std::max(1, num(d, "fenetre", 18));
    if (etat == "fenetre") fb.text(S, W, 0, std::to_string(left) + " s", true, 'r');
    fb.hline(13);
    const int lock0 = num(d, "lock0"), lock = num(d, "lock"), wifi = num(d, "wifi"), pedal = num(d, "pedal");
    struct Row { const char *k, *v; bool changed; } rows[3] = {
        {"1 Carte", lock ? "verrouillée" : "normale", lock != lock0},
        {"5 Wi-Fi", wifi ? "hotspot" : "maison", wifi != 0},
        {"6-10 Mode", pedal ? "PiPedal seul" : "complet", pedal != 0},
    };
    for (int i = 0; i < 3; i++) {
        const int y = 15 + i * 12;
        if (rows[i].changed) fb.rect(0, y - 1, W, 12, true);
        fb.text(S, 1, y, rows[i].k, !rows[i].changed);
        fb.text(S, W - 1, y, rows[i].v, !rows[i].changed, 'r');
    }
    fb.rect(0, 54, W, 9, false);
    if (etat == "fenetre") fb.rect(0, 54, std::min(W, W * left / win), 9, true);
    else fb.text(S, W / 2, 52, "attente du Captain", true, 'c');
}

void screen_reboot(Fb &fb, const KV &d)
{
    const bool lock = num(d, "lock");
    fb.rect(55, 14, 18, 14, true);                     // cadenas
    fb.rect(58, 4, 12, 11, false);
    fb.rect(59, 5, 10, 9, false);
    fb.rect(63, 18, 2, 6, true, false);
    fb.text(S, W / 2, 34, lock ? "Carte verrouillée" : "Carte normale", true, 'c');
    fb.text(S, W / 2, 48, "redémarrage...", true, 'c');
}

/* Démarrage de la session : true quand tout est prêt. */
bool screen_session(Fb &fb)
{
    KV b, p, k;
    read_kv("/dev/shm/pb-boot", b);
    const bool pedal_only = str(b, "mode") == "pedal";
    read_kv("/dev/shm/pb-ecran-pedal", p);
    double age = 99;
    const bool bridge = read_kv("/dev/shm/pb-ecran", k, &age) && age < 1.5;
    const bool steps[4] = {proc_running({"ppdl_main"}) && !str(p, "preset").empty(),
                           proc_running({"h2cli", "hydrogen"}), proc_running({"sooperlooper"}), bridge};
    static const char *NAME[4] = {"PiPedal", "Batterie", "Looper", "Pont"};
    fb.text(S, 0, 0, "DÉMARRAGE");
    if (pedal_only) fb.text(S, W, 0, "PiPedal seul", true, 'r');
    fb.hline(13);
    const int n = pedal_only ? 1 : 4;
    bool first_wait = true;
    for (int i = 0; i < n; i++) {
        const int y = 15 + i * 9;
        fb.text(S, 0, y, NAME[i]);
        if (steps[i]) fb.text(S, W, y, "ok", true, 'r');
        else if (first_wait) {
            fb.text(S, W, y, std::string(1 + (int)(now_s() * 3) % 3, '.'), true, 'r');
            first_wait = false;
        }
    }
    if (num(b, "wifi")) fb.text(S, 0, 52, "Hotspot 192.168.60.1");
    bool ready = steps[0];
    if (!pedal_only) for (int i = 1; i < 4; i++) ready = ready && steps[i];
    return ready;
}

/* Démarrage : rend true tant qu'il occupe l'écran ; contrast : pour le fondu. */
bool render_boot(Canvas &cv, Fb &fb, int &contrast)
{
    contrast = 0x80;
    if (g_boot == Boot::Off) return false;
    const double t = (now_s() - g_phase_t0) * 1000;
    if (g_boot == Boot::Intro) {
        if (t < anim::T_END + anim::FADE) { anim::frame(cv, fb, t, contrast); return true; }
        g_boot = Boot::Wait;
        g_phase_t0 = now_s();
    }
    if (g_boot == Boot::Logo) {                        // DAVIS : prêt à jouer
        const double tl = anim::T2 + t;
        if (tl < anim::T_END + anim::FADE) { anim::frame(cv, fb, tl, contrast); return true; }
        g_boot = Boot::Off;
        return false;
    }
    KV d;
    if (read_kv("/dev/shm/pb-demarrage", d)) {         // fenêtre START, ou redémarrage
        if (str(d, "etat") == "redemarre") screen_reboot(fb, d);
        else screen_start_window(fb, d);
        return true;
    }
    if (screen_session(fb) || now_s() - g_boot_t0 > 150) {   // prêt (ou trop long : les pages normales)
        g_boot = Boot::Logo;
        g_phase_t0 = now_s();
    }
    return true;
}

void render(Fb &fb)
{
    KV d;
    if (read_kv("/dev/shm/pb-demarrage", d)) {         // fenêtre START (même hors démarrage : à la main)
        if (str(d, "etat") == "redemarre") screen_reboot(fb, d);
        else screen_start_window(fb, d);
        return;
    }
    KV k;
    double age = 99;
    const bool bridge = read_kv("/dev/shm/pb-ecran", k, &age) && age < 1.5;
    const int page = bridge ? num(k, "page", 0) : 0;
    switch (page) {
    case 1: case 3: screen_drum(fb, k, page); break;
    case 2: screen_browse(fb, k); break;
    case 4: screen_loop(fb, k); break;
    case 5: screen_start_window(fb, d); break;
    case 6: screen_saves(fb, k); break;
    default: screen_pedal(fb); break;
    }
}

} // namespace

int main(int argc, char **argv)
{
    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    if (!font_load(S, "Lat15-Terminus12x6.psf.gz") || !font_load(M, "Lat15-TerminusBold16.psf.gz") ||
        !font_load(B, "Lat15-TerminusBold20x10.psf.gz")) {
        say("pb_display : polices Terminus absentes de %s", FONT_DIR);
        return 1;
    }
    Oled o;
    if (!o.open_all()) return 1;
    o.init();
    const std::string arg = argc > 1 ? argv[1] : "";
    if (arg == "off") { o.off(); return 0; }
    /* --demarrage (service) : animation, START, session, DAVIS ; --logo : DAVIS seul. */
    if (arg == "--demarrage") g_boot = Boot::Intro;
    if (arg == "--service") {                          // service : l'animation seulement au démarrage du Pi
        double up = 1e9;
        if (FILE *f = std::fopen("/proc/uptime", "r")) { if (std::fscanf(f, "%lf", &up) != 1) up = 1e9; std::fclose(f); }
        if (up < 90) g_boot = Boot::Intro;             // (pas à une relance du service)
    }
    if (arg == "--logo") g_boot = Boot::Logo;
    g_boot_t0 = g_phase_t0 = now_s();
    say("pb_display : écran OLED en marche%s", g_boot == Boot::Intro ? " (démarrage)" : "");
    Fb last;
    bool first = true;
    int shown_contrast = 0x80;
    Canvas cv;
    while (!g_stop) {
        Fb fb;
        int contrast = 0x80;
        if (!render_boot(cv, fb, contrast)) render(fb);
        if (contrast != shown_contrast) { o.cmd({0x81, (uint8_t)contrast}); shown_contrast = contrast; }
        if (first || std::memcmp(fb.b, last.b, sizeof fb.b) != 0) { o.show(fb); last = fb; first = false; }
        usleep(40000);                                 // 25 images par seconde au plus
    }
    /* Le Pi redémarre pour changer la carte : « redémarrage... » reste affiché. */
    KV d;
    if (read_kv("/dev/shm/pb-demarrage", d) && str(d, "etat") == "redemarre") {
        say("pb_display : arrêté, écran laissé sur « redémarrage »");
        return 0;
    }
    o.off();
    say("pb_display : arrêté, écran éteint");
    return 0;
}
