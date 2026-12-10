// vhs_cli: render one trck-vhs frame from the command line, with no Resolve
// involved. It exists so the model can be looked at and tested, and the Metal
// path checked against the CPU path.
//
//   vhs_cli -o out.ppm --from a.ppm --to b.ppm [--metal] [--flip] [key=value ...]
//
// Images are binary PPM (P6, 8-bit). Keys are the VhsSettings field names;
// `progress` is the host's Transition value and `frame` its frame number.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/VhsCpu.h"
#include "../src/VhsSettings.h"

#ifdef VHS_WITH_METAL
bool VhsRenderMetalStandalone(const VhsParams& p, const float* from, const float* to,
                              float* dst, std::string& err);
#endif

static bool readPPM(const char* path, int& w, int& h, std::vector<float>& rgba)
{
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[3] = {};
    if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P6") != 0) { fclose(f); return false; }
    int vals[3], got = 0;
    while (got < 3)
    {
        int c = fgetc(f);
        if (c == '#') { while (c != '\n' && c != EOF) c = fgetc(f); continue; }
        if (c == EOF) { fclose(f); return false; }
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        ungetc(c, f);
        if (fscanf(f, "%d", &vals[got]) != 1) { fclose(f); return false; }
        ++got;
    }
    fgetc(f);                                   // the single whitespace byte
    w = vals[0]; h = vals[1];
    if (vals[2] != 255 || w <= 0 || h <= 0) { fclose(f); return false; }
    std::vector<unsigned char> raw((size_t)w * h * 3);
    bool ok = fread(raw.data(), 1, raw.size(), f) == raw.size();
    fclose(f);
    if (!ok) return false;
    rgba.resize((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; ++i)
    {
        for (int c = 0; c < 3; ++c)
            rgba[i * 4 + c] = raw[i * 3 + c] / 255.0f;
        rgba[i * 4 + 3] = 1.0f;
    }
    return true;
}

static bool writePPM(const char* path, int w, int h, const std::vector<float>& rgba, bool flip)
{
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    std::vector<unsigned char> row((size_t)w * 3);
    for (int y = 0; y < h; ++y)
    {
        const float* s = &rgba[(size_t)(flip ? h - 1 - y : y) * w * 4];
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
            {
                float v = s[x * 4 + c] * 255.0f + 0.5f;
                row[x * 3 + c] = (unsigned char)(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v));
            }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
    return true;
}

static void flipRows(std::vector<float>& img, int w, int h)
{
    std::vector<float> t(img.size());
    for (int y = 0; y < h; ++y)
        memcpy(&t[(size_t)y * w * 4], &img[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4 * sizeof(float));
    img.swap(t);
}

static bool setKey(VhsSettings& s, int& width, int& height, const std::string& k, double v)
{
#define K(field) if (k == #field) { s.field = (decltype(s.field))v; return true; }
    if (k == "width")  { width = (int)v;  return true; }
    if (k == "height") { height = (int)v; return true; }
    K(progress) K(frame) K(seed)
    K(cut) K(hold) K(amount) K(roll) K(rollWindow) K(blanking)
    K(bands) K(bandHeight) K(bandDrift) K(tear) K(bandNoise) K(streaks)
    K(lines) K(jitter) K(vJitter) K(flag) K(flagHeight) K(headSwitch) K(headSwitchHeight)
    K(softness) K(chromaSoft) K(chromaDelay) K(chromaLoss) K(chromaNoise) K(snow) K(dropouts)
#undef K
    return false;
}

int main(int argc, char** argv)
{
    VhsSettings s;
    int width = 0, height = 0;
    const char* out = nullptr;
    const char* fromPath = nullptr;
    const char* toPath = nullptr;
    bool metal = false, flip = false;

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc)           out = argv[++i];
        else if (a == "--from" && i + 1 < argc)  fromPath = argv[++i];
        else if (a == "--to" && i + 1 < argc)    toPath = argv[++i];
        else if (a == "--metal")                 metal = true;
        else if (a == "--flip")                  flip = true;
        else
        {
            size_t eq = a.find('=');
            if (eq == std::string::npos || !setKey(s, width, height, a.substr(0, eq), atof(a.c_str() + eq + 1)))
            {
                fprintf(stderr, "vhs_cli: unknown argument '%s'\n", a.c_str());
                return 2;
            }
        }
    }
    if (!out || !fromPath || !toPath)
    {
        fprintf(stderr, "usage: vhs_cli -o out.ppm --from a.ppm --to b.ppm [--metal] [--flip] [key=value ...]\n");
        return 2;
    }

    int aw, ah, bw, bh;
    std::vector<float> a, b;
    if (!readPPM(fromPath, aw, ah, a) || !readPPM(toPath, bw, bh, b))
    {
        fprintf(stderr, "vhs_cli: cannot read the inputs as 8-bit binary PPM\n");
        return 1;
    }
    if (flip)                                   // store them bottom row first, as a host would
    {
        flipRows(a, aw, ah);
        flipRows(b, bw, bh);
    }
    if (width <= 0)  width = aw;
    if (height <= 0) height = ah;

    VhsParams p = vhs_make_params(s, width, height, aw, ah, bw, bh, flip);
    std::vector<float> dst((size_t)width * height * 4);

    if (metal)
    {
#ifdef VHS_WITH_METAL
        std::string err;
        if (!VhsRenderMetalStandalone(p, a.data(), b.data(), dst.data(), err))
        {
            fprintf(stderr, "vhs_cli: metal: %s\n", err.c_str());
            return 1;
        }
#else
        fprintf(stderr, "vhs_cli: built without Metal\n");
        return 1;
#endif
    }
    else
    {
        vhs_render_cpu(p, a.data(), b.data(), dst.data());
    }

    if (!writePPM(out, width, height, dst, flip))
    {
        fprintf(stderr, "vhs_cli: cannot write %s\n", out);
        return 1;
    }
    return 0;
}
