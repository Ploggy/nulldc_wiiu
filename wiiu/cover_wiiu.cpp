#include <coreinit/thread.h>
#include <curl/curl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <ctype.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <vector>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_THREAD_LOCALS
#include "../third_party/stb/stb_image.h"
#include "cover_wiiu.h"

namespace
{
const int BOX_W = 250, BOX_H = 260;
struct Image { int w = 0, h = 0; std::vector<uint32_t> px; };
std::string want, job, dir;   // disc paths; job and result belong to the worker until done
Image result;
std::string error;   // error is the worker's until done
std::atomic<bool> done{false}, quit{false};
bool busy, fresh;
std::atomic<bool> online{false};   // the worker is on the network, not just reading the SD card
std::string synopsis;              // the worker's until done
struct Entry { Image image; std::string text, message; };
std::map<std::string, Entry> cache;   // by disc path, so that going back to a game is instant
OSThread thread;
alignas(16) uint8_t stack[256 * 1024];

size_t append(char *p, size_t s, size_t n, void *out)
{
    std::string *o = (std::string *)out;
    if (quit || o->size() + s * n > 4 * 1024 * 1024)
        return 0;
    o->append(p, s * n);
    return s * n;
}

// 1 = got it; else 0 with the reason in error (quit and "can't connect" included)
int get(const std::string &url, std::string &data)
{
    online = true;
    CURL *c = curl_easy_init();
    if (!c)
        return 0;
    data.clear();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, "nullDC4WiiU");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &data);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);   // as the updater does: no CA bundle on the console
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    const CURLcode res = curl_easy_perform(c);
    long http = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_cleanup(c);
    if (res == CURLE_OK && !data.empty())
        return 1;
    error = std::string("Download failed: ") + curl_easy_strerror(res) + " (HTTP " + std::to_string(http) + ")";
    return 0;
}

// a file in the Dreamcast box art folder of libretro-thumbnails' GitHub copy ("" = the list of files)
bool fetch(const std::string &file, std::string &data)
{
    if (file.empty())
        return get("https://api.github.com/repos/libretro-thumbnails/Sega_-_Dreamcast/git/trees/master?recursive=1", data);
    std::string name = file;
    for (int hop = 0; hop < 2 && !quit; hop++)
    {
        char *esc = curl_easy_escape(NULL, name.c_str(), 0);
        const std::string url = std::string("https://raw.githubusercontent.com/libretro-thumbnails/Sega_-_Dreamcast/"
                                            "master/Named_Boxarts/") + (esc ? esc : "");
        curl_free(esc);
        if (!get(url, data))
            return false;
        // some entries are links: the file holds the other one's name
        if (data.size() > 300 || data.size() < 4 || data.compare(data.size() - 4, 4, ".png"))
            return true;
        name = data;
    }
    return false;
}

// "Sonic Adventure 2 (USA) (En,Ja)" -> "sonicadventure2": what two releases of a game share
std::string title(const std::string &name)
{
    std::string t;
    for (char ch : name.substr(0, std::min(name.find('('), name.find('['))))
        if (isalnum((unsigned char)ch))
            t += (char)tolower((unsigned char)ch);
    return t;
}

// the listed cover with the same title, preferring this name's region, then USA, then the shortest name
std::string best_match(const std::vector<std::string> &list, const std::string &name)
{
    const std::string want_title = title(name);
    const size_t open = name.find('(');
    const std::string region = open == std::string::npos ? "" : name.substr(open, name.find(')', open) - open + 1);
    std::string best;
    int best_score = -1;
    for (const std::string &n : list)
    {
        if (want_title.empty() || title(n) != want_title)
            continue;
        const int score = (!region.empty() && n.find(region) != std::string::npos ? 4000 : 0) +
                          (n.find("(USA") != std::string::npos ? 2000 : 0) + 1000 - (int)std::min<size_t>(n.size(), 999);
        if (score > best_score)
            best = n, best_score = score;
    }
    return best;
}

// the names in GitHub's list of files, without ".png"; kept for the session (the worker's only)
std::vector<std::string> parse_listing(const std::string &json)
{
    std::vector<std::string> out;
    for (size_t a = 0; (a = json.find("Named_Boxarts/", a)) != std::string::npos;)
    {
        a += 14;
        const size_t z = json.find('"', a);
        if (z == std::string::npos)
            break;
        if (z - a > 4 && !json.compare(z - 4, 4, ".png"))
            out.push_back(json.substr(a, z - a - 4));
        a = z;
    }
    return out;
}

bool decode(const std::string &data, Image &out)
{
    int w, h, n;
    if (!stbi_info_from_memory((const stbi_uc *)data.data(), data.size(), &w, &h, &n) || w > 2048 || h > 2048)
        return false;
    stbi_uc *src = stbi_load_from_memory((const stbi_uc *)data.data(), data.size(), &w, &h, &n, 4);
    if (!src)
        return false;
    out.w = BOX_W;
    out.h = h * BOX_W / w;
    if (out.h > BOX_H)
        out.h = BOX_H, out.w = w * BOX_H / h;
    out.px.resize(out.w * out.h);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++)
        {
            const stbi_uc *p = src + ((y * h / out.h) * w + x * w / out.w) * 4;
            out.px[y * out.w + x] = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | 255;
        }
    stbi_image_free(src);
    return true;
}

// the disc file's name, then its folder's (for "disc.gdi"), each as is, without "(Disc n)", and with a region
std::vector<std::string> names(const std::string &path)
{
    std::vector<std::string> bases, out;
    const size_t slash = path.find_last_of('/');
    std::string file = path.substr(slash + 1);
    bases.push_back(file.substr(0, file.find_last_of('.')));
    if (slash != std::string::npos && slash)
        bases.push_back(path.substr(path.find_last_of('/', slash - 1) + 1, slash - path.find_last_of('/', slash - 1) - 1));
    for (std::string b : bases)
    {
        for (char &ch : b)
            if (std::string("&*/:`<>?\\|\"").find(ch) != std::string::npos)
                ch = '_';
        out.push_back(b);
        const size_t disc = b.find(" (Disc ");
        if (disc != std::string::npos)
            b.erase(disc, b.find(')', disc) - disc + 1), out.push_back(b);
        if (b.find('(') == std::string::npos)
            for (const char *r : { " (USA)", " (Europe)", " (Japan)" })
                out.push_back(b + r);
    }
    return out;
}

bool read_file(const std::string &path, std::string &data)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    data.clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && data.size() < 4 * 1024 * 1024)
        data.append(buf, n);
    fclose(f);
    return !data.empty();
}

// a Wikipedia JSON string from its opening quote, as the menu's ASCII font can show it
std::string json_string(const std::string &j, size_t a)
{
    std::string out;
    bool foreign = false;   // a "(...)" with Japanese and the like in it is dropped whole
    size_t paren = std::string::npos;
    for (size_t i = a + 1; i < j.size() && j[i] != '"'; i++)
    {
        unsigned c = (unsigned char)j[i];
        if (c == '\\' && i + 1 < j.size())
        {
            c = (unsigned char)j[++i];
            if (c == 'u' && i + 4 < j.size())
                c = strtoul(j.substr(i + 1, 4).c_str(), NULL, 16), i += 4;
            else if (c == 'n' || c == 't')
                c = ' ';
        }
        else if (c >= 0xC0)   // UTF-8
        {
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= 0x3F >> more;
            while (more-- && i + 1 < j.size())
                c = c << 6 | (j[++i] & 0x3F);
        }
        if (c == 0x2013 || c == 0x2014) c = '-';
        else if (c == 0x2018 || c == 0x2019) c = '\'';
        else if (c == 0x201C || c == 0x201D) c = '"';
        else if (c == 0xE9) c = 'e';
        else if (c == 0xA0) c = ' ';
        if (c == '(')
            paren = out.size(), foreign = false;
        if (c >= 32 && c < 127)
            out += (char)c;
        else if (c >= 0x2E80)
            foreign = true;
        if (c == ')' && paren != std::string::npos)
        {
            if (foreign)
                out.erase(paren > 0 ? paren - 1 : 0);
            paren = std::string::npos;
        }
    }
    return out;
}

// the intro of the Wikipedia article that the game's name finds, if its title is the game's
std::string lookup_synopsis(const std::string &name)
{
    std::string game = name.substr(0, std::min(name.find(" ("), name.find(" [")));
    const size_t the = game.find(", The");
    if (the != std::string::npos)
        game = "The " + game.erase(the, 5);
    char *esc = curl_easy_escape(NULL, (game + " Dreamcast video game").c_str(), 0);
    std::string url = "https://en.wikipedia.org/w/api.php?action=query&format=json&formatversion=2&generator=search"
                      "&gsrlimit=5&prop=extracts&exintro=1&explaintext=1&exlimit=max&gsrsearch=";
    url += esc ? esc : "";
    curl_free(esc);
    std::string data, best;
    if (quit || !get(url, data))
        return "";
    const std::string wanted = title(game);
    for (size_t a = 0; (a = data.find("\"title\":\"", a)) != std::string::npos; a++)
    {
        const std::string t = title(json_string(data, a + 8));
        const size_t x = data.find("\"extract\":\"", a), next = data.find("\"title\":\"", a + 1);
        if (t.empty() || x == std::string::npos || x > next)
            continue;
        if (t == wanted)
            return json_string(data, x + 10);
        if (best.empty() && (t.find(wanted) != std::string::npos || wanted.find(t) != std::string::npos))
            best = json_string(data, x + 10);
    }
    return best;
}

int worker(int, const char **)
{
    result = Image();
    error.clear();
    const std::vector<std::string> list = names(job);
    std::string data;
    bool found = false;
    for (const std::string &n : list)   // saved covers first (also the person's own)
        if (!found && read_file(dir + "/" + n + ".png", data))
            found = decode(data, result);
    // the exact name first: one request, no list needed
    if (!found && !quit && fetch(list[0] + ".png", data) && (found = decode(data, result)))
    {
        mkdir(dir.c_str(), 0777);
        if (FILE *f = fopen((dir + "/" + list[0] + ".png").c_str(), "wb"))
        {
            const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
            if (fclose(f) || !ok)
                remove((dir + "/" + list[0] + ".png").c_str());
        }
    }
    error.clear();
    static std::vector<std::string> listing;
    if (!found && !quit && listing.empty() && fetch("", data))
        listing = parse_listing(data);
    if (!found && !quit && !listing.empty())
    {
        std::string match;
        for (const std::string &n : list)   // the file's name first, then its folder's
            if (match.empty())
                match = best_match(listing, n);
        if (match.empty())
            error = "No cover matches \"" + list[0] + "\"";
        else if (fetch(match + ".png", data))
        {
            found = decode(data, result);
            if (!found)
                error = "Couldn't read the image (" + std::to_string(data.size()) + " bytes)";
            else
            {
                mkdir(dir.c_str(), 0777);
                const std::string save = dir + "/" + list[0] + ".png";
                if (FILE *f = fopen(save.c_str(), "wb"))
                {
                    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
                    if (fclose(f) || !ok)
                        remove(save.c_str());
                }
            }
        }
    }
    if (!found && error.empty())
        error = "The server's cover list was empty";
    const std::string why = error;   // the cover's, not the synopsis lookup's
    synopsis.clear();
    const std::string text_file = dir + "/" + list[0] + ".txt";
    if (!quit && !read_file(text_file, synopsis))
    {
        synopsis = lookup_synopsis(list[0]);
        if (!synopsis.empty())
        {
            mkdir(dir.c_str(), 0777);
            if (FILE *f = fopen(text_file.c_str(), "wb"))
            {
                fwrite(synopsis.data(), 1, synopsis.size(), f);
                fclose(f);
            }
        }
    }
    error = why;
    done = true;
    return 0;
}

void pump()
{
    if (busy && done)
    {
        OSJoinThread(&thread, NULL);
        busy = false;
        if (cache.size() >= 40)
            cache.clear();
        if (!quit)
            cache[job] = Entry{result, synopsis, error};
        fresh = true;
    }
    if (!busy && !want.empty() && !cache.count(want))
    {
        job = want;
        done = false;
        online = false;
        quit = false;
        if (OSCreateThread(&thread, (OSThreadEntryPointFn)worker, 0, NULL, stack + sizeof(stack), sizeof(stack),
                           20, OS_THREAD_ATTRIB_AFFINITY_ANY))
        {
            busy = true;
            OSResumeThread(&thread);
        }
    }
}
}

void cover_request(const char *covers_dir, const char *disc_path)
{
    if (!busy)
    {
        curl_global_init(CURL_GLOBAL_DEFAULT);   // counted by curl; safe beside the updater's
        dir = covers_dir;
    }
    want = disc_path;
    pump();
}

bool cover_changed()
{
    pump();
    static bool was_online;
    if (busy && online != was_online)
        fresh = true;
    was_online = online;
    const bool was = fresh;
    fresh = false;
    return was;
}

bool cover_image(const uint32_t **px, int *w, int *h)
{
    const auto it = cache.find(want);
    if (it == cache.end() || it->second.image.px.empty())
        return false;
    *px = it->second.image.px.data();
    *w = it->second.image.w;
    *h = it->second.image.h;
    return true;
}

const char *cover_message()
{
    const auto it = cache.find(want);
    if (it != cache.end())
        return it->second.image.px.empty() ? it->second.message.c_str() : "";
    return busy && job == want && online ? "Downloading..." : "";
}

const char *cover_synopsis()
{
    const auto it = cache.find(want);
    return it == cache.end() ? "" : it->second.text.c_str();
}

void cover_stop()
{
    quit = true;
    if (busy)
        OSJoinThread(&thread, NULL);
    busy = false;
    want.clear();
}
