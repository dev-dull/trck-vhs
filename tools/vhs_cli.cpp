// vhs_cli: render one trck-vhs frame from the command line, with no Resolve
// involved. It exists so the model can be looked at and tested, and the Metal
// path checked against the CPU path.
//
//   vhs_cli -o out.ppm --from a.ppm --to b.ppm [--metal] [--flip]
//           [--pad BYTES] [--negative-stride] [key=value ...]
//
// --pad and --negative-stride lay the images out as a host may, with padding
// after each row or with rows running backwards through memory, and render
// through the CPU path that copes with that.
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
    bool ok = fprintf(f, "P6\n%d %d\n255\n", w, h) > 0;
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
        if (fwrite(row.data(), 1, row.size(), f) != row.size())
            ok = false;
    }
    // a full disk can surface only when the buffer is flushed, at the close
    if (fclose(f) != 0)
        ok = false;
    return ok;
}

static void flipRows(std::vector<float>& img, int w, int h)
{
    std::vector<float> t(img.size());
    for (int y = 0; y < h; ++y)
        memcpy(&t[(size_t)y * w * 4], &img[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4 * sizeof(float));
    img.swap(t);
}

// A copy of a packed image laid out with `pad` bytes after each row, rows
// running backwards through memory if `negative`. `ref` describes it.
struct Strided
{
    std::vector<char> mem;
    VhsImageRef ref;
};

static void makeStrided(Strided& out, const float* data, int w, int h, long pad, bool negative)
{
    const long tight = (long)w * 4 * (long)sizeof(float);
    const long stride = tight + pad;
    out.mem.assign((size_t)(stride * h), (char)0x7f);
    char* first = negative ? out.mem.data() + (h - 1) * stride : out.mem.data();
    const long step = negative ? -stride : stride;
    if (data)
        for (int r = 0; r < h; ++r)
            memcpy(first + r * step, data + (size_t)r * w * 4, (size_t)tight);
    out.ref = { first, step, w, h };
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
    bool metal = false, flip = false, negative = false;
    long pad = 0;

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc)           out = argv[++i];
        else if (a == "--from" && i + 1 < argc)  fromPath = argv[++i];
        else if (a == "--to" && i + 1 < argc)    toPath = argv[++i];
        else if (a == "--metal")                 metal = true;
        else if (a == "--flip")                  flip = true;
        else if (a == "--pad" && i + 1 < argc)   pad = atol(argv[++i]);
        else if (a == "--negative-stride")       negative = true;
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

    if ((pad < 0 || pad % 4) || ((pad || negative) && metal))
    {
        fprintf(stderr, "vhs_cli: --pad takes a multiple of 4 bytes, and the strided layouts are CPU only\n");
        return 2;
    }

    if (pad || negative)
    {
        Strided sa, sb, sd;
        makeStrided(sa, a.data(), aw, ah, pad, negative);
        makeStrided(sb, b.data(), bw, bh, pad, negative);
        makeStrided(sd, nullptr, width, height, pad, negative);
        vhs_render_cpu_strided(p, sa.ref, sb.ref, const_cast<void*>(sd.ref.data), sd.ref.rowBytes);
        std::vector<float> packed;
        const float* got = vhs_packed(sd.ref, packed);
        memcpy(dst.data(), got, dst.size() * sizeof(float));
    }
    else if (metal)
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
