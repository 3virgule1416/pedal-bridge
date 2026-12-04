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
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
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
        spi = ::open("/dev/spidev0.0", O_RDWR);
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
                if (ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &req) == 0) gpio = req.fd;
                else say("pb_display : GPIO %d et %d pris par un autre programme ?", PIN_DC, PIN_RST);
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
    if (!ok || str(p, "preset").empty()) { fb.text(S, W / 2, 30, "PiPedal...", true, 'c'); return; }
    big(fb, 2, 0, W, 22, str(p, "preset"), true);
    if (num(p, "pn") > 0) {
        const std::string pos = std::to_string(num(p, "pi")) + "/" + std::to_string(num(p, "pn"));
        const int tw = 6 * S.w + 3 + (int)pos.size() * 4 - 1, x = (W - tw) / 2;
        fb.text(S, x, 52, "preset");
        fb.tiny(x + 6 * S.w + 3, 52, pos);
    }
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
    if (!next.empty()) line(fb, S, 13, 0, W - 46, 52, "> " + upper(next));
    else fb.text(S, 0, 52, std::to_string(num(k, "bpm")) + " BPM " + std::to_string(num(k, "bpb", 4)) + "/4");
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
    for (int i = 0; i < 4; i++) {
        char key[3] = {'l', (char)('1' + i), 0};
        const std::string v = str(k, key);
        const int st = std::atoi(v.c_str());
        const size_t c = v.find(',');
        const int bars = c == std::string::npos ? 0 : std::atoi(v.c_str() + c + 1);
        const bool on = i + 1 == sel;
        const int x = i * 32;
        fb.rect(x, 15, 31, 27, on);
        std::string top = std::to_string(i + 1);
        if (bars > 0) top += " " + std::to_string(bars) + "m";
        fb.text(S, x + 16, 16, top, !on, 'c');
        if (st != 2 || blink) fb.text(S, x + 16, 28, st >= 0 && st <= 8 ? WORD[st] : "?", !on, 'c');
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

void screen_start(Fb &fb)
{
    fb.text(B, W / 2, 6, "START", true, 'c');
    fb.hline(30);
    fb.text(S, 0, 34, "1 carte    5 wifi");
    fb.text(S, 0, 48, "6-10 PiPedal seul");
}

void render(Fb &fb)
{
    if (access("/dev/shm/pb-demarrage", F_OK) == 0) { screen_start(fb); return; }
    KV k;
    double age = 99;
    const bool bridge = read_kv("/dev/shm/pb-ecran", k, &age) && age < 1.5;
    const int page = bridge ? num(k, "page", 0) : 0;
    switch (page) {
    case 1: case 3: screen_drum(fb, k, page); break;
    case 2: screen_browse(fb, k); break;
    case 4: screen_loop(fb, k); break;
    case 5: screen_start(fb); break;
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
    if (argc > 1 && std::strcmp(argv[1], "off") == 0) { o.off(); return 0; }
    say("pb_display : écran OLED en marche");
    Fb last;
    bool first = true;
    while (!g_stop) {
        Fb fb;
        render(fb);
        if (first || std::memcmp(fb.b, last.b, sizeof fb.b) != 0) { o.show(fb); last = fb; first = false; }
        usleep(40000);                                 // 25 images par seconde au plus
    }
    o.off();
    say("pb_display : arrêté, écran éteint");
    return 0;
}
