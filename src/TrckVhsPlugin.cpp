// trck-vhs: the OpenFX plugin. Clips, parameters and the render call; the
// picture itself is made by VhsCore.h, on Metal when the host offers it and
// on the CPU otherwise.

#include "TrckVhsPlugin.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <os/log.h>

#include "ofxsImageEffect.h"

#include "MetalKernels.h"
#include "VhsCpu.h"
#include "VhsSettings.h"

#define kPluginName        "trck-vhs"
#define kPluginGrouping    "trck-vhs"
#define kPluginDescription "A cut between two clips buried in a VHS deck losing its tracking: " \
                           "noise bars, torn lines and a vertical roll that brings the next " \
                           "clip in over the blanking bar."
#define kPluginIdentifier  "com.github.dev-dull.trckvhs"
#define kPluginVersionMajor 1
#define kPluginVersionMinor 0

namespace {

// ------------------------------------------------------------ parameter tables
//
// Every control is one row: where it lives in VhsSettings, how it is labelled,
// and its range. describeInContext() and the render both walk these, so a
// control is added in exactly one place.

struct DoubleRow
{
    const char* name; const char* label; const char* group;
    double VhsSettings::* field;
    double lo, hi, step;
    const char* hint;
};

struct IntRow
{
    const char* name; const char* label; const char* group;
    int VhsSettings::* field;
    int lo, hi;
    const char* hint;
};

const char* const kGroups[][2] = {
    { "grpTransition", "Transition" },
    { "grpTracking",   "Tracking" },
    { "grpTimebase",   "Timebase" },
    { "grpSignal",     "Signal" },
};

const DoubleRow kDoubles[] = {
    { "cut", "Cut Point", "grpTransition", &VhsSettings::cut, 0.0, 1.0, 0.01,
      "Where in the transition the picture changes clip, and where the "
      "disturbance is worst." },
    { "hold", "Hold", "grpTransition", &VhsSettings::hold, 0.0, 1.0, 0.01,
      "How much of the transition, centred on the cut, is at full strength." },
    { "amount", "Amount", "grpTransition", &VhsSettings::amount, 0.0, 2.0, 0.01,
      "Everything at once. 1 is a badly mistracked tape." },
    { "rollWindow", "Roll Time", "grpTransition", &VhsSettings::rollWindow, 0.02, 1.0, 0.01,
      "How much of the transition, centred on the cut, the roll takes." },
    { "blanking", "Blanking Bar", "grpTransition", &VhsSettings::blanking, 0.0, 0.3, 0.005,
      "Height of the black bar between frames as the picture rolls." },

    { "bandHeight", "Band Height", "grpTracking", &VhsSettings::bandHeight, 0.01, 0.5, 0.005,
      "Height of each noise band at the peak. They narrow as it eases off." },
    { "bandDrift", "Band Drift", "grpTracking", &VhsSettings::bandDrift, 0.0, 6.0, 0.05,
      "Screen heights the bands travel over the transition." },
    { "tear", "Tear", "grpTracking", &VhsSettings::tear, 0.0, 400.0, 1.0,
      "How far lines inside a band are pulled sideways, in pixels at 1080p." },
    { "bandNoise", "Band Snow", "grpTracking", &VhsSettings::bandNoise, 0.0, 1.0, 0.01,
      "How much of a band is noise rather than picture." },
    { "streaks", "Streaks", "grpTracking", &VhsSettings::streaks, 0.0, 1.0, 0.01,
      "White streaks across the band." },

    { "lines", "Tape Lines", "grpTimebase", &VhsSettings::lines, 120.0, 1200.0, 10.0,
      "Lines in a frame. The jitter moves whole lines; 480 is NTSC's picture." },
    { "jitter", "Line Jitter", "grpTimebase", &VhsSettings::jitter, 0.0, 30.0, 0.1,
      "Line-to-line wobble from timebase error, in pixels at 1080p." },
    { "vJitter", "Vertical Jitter", "grpTimebase", &VhsSettings::vJitter, 0.0, 60.0, 0.5,
      "How far the picture bounces up and down from frame to frame, in pixels at 1080p." },
    { "flag", "Flagging", "grpTimebase", &VhsSettings::flag, 0.0, 300.0, 1.0,
      "Skew at the top of the frame, in pixels at 1080p." },
    { "flagHeight", "Flagging Height", "grpTimebase", &VhsSettings::flagHeight, 0.01, 0.5, 0.005,
      "How far down the frame the skew reaches." },
    { "headSwitch", "Head Switching", "grpTimebase", &VhsSettings::headSwitch, 0.0, 300.0, 1.0,
      "Skew in the noisy strip at the bottom of the frame, in pixels at 1080p." },
    { "headSwitchHeight", "Head Switching Height", "grpTimebase", &VhsSettings::headSwitchHeight,
      0.0, 0.2, 0.002, "Height of that strip." },

    { "softness", "Luma Softness", "grpSignal", &VhsSettings::softness, 0.0, 20.0, 0.1,
      "Horizontal blur of the picture, in pixels at 1080p." },
    { "chromaSoft", "Chroma Softness", "grpSignal", &VhsSettings::chromaSoft, 0.0, 60.0, 0.5,
      "Horizontal blur of the colour, which VHS records at a fraction of the "
      "luma's bandwidth." },
    { "chromaDelay", "Chroma Delay", "grpSignal", &VhsSettings::chromaDelay, -40.0, 40.0, 0.5,
      "How far the colour lags the picture, in pixels at 1080p." },
    { "chromaLoss", "Chroma Loss", "grpSignal", &VhsSettings::chromaLoss, 0.0, 1.0, 0.01,
      "How much colour drains out at the peak." },
    { "chromaNoise", "Chroma Noise", "grpSignal", &VhsSettings::chromaNoise, 0.0, 1.0, 0.01,
      "Smears of false colour along the lines." },
    { "snow", "Snow", "grpSignal", &VhsSettings::snow, 0.0, 1.0, 0.005,
      "Noise over the whole picture." },
    { "dropouts", "Dropouts", "grpSignal", &VhsSettings::dropouts, 0.0, 1.0, 0.005,
      "Chance that a line carries a white dropout streak." },
};

const IntRow kInts[] = {
    { "roll", "Roll", "grpTransition", &VhsSettings::roll, 0, 4,
      "Whole frames the picture rolls through. The next clip arrives above the "
      "blanking bar. 0 is a straight cut at the cut point." },
    { "bands", "Bands", "grpTracking", &VhsSettings::bands, 0, VHS_MAX_BANDS,
      "Number of tracking noise bands." },
    { "seed", "Seed", "grpSignal", &VhsSettings::seed, 0, 9999,
      "Picks a different pattern of noise and band placement." },
};

template <typename T, size_t N> size_t countOf(T (&)[N]) { return N; }

std::atomic<int> gLogBudget{12};                // enough to see what the host does, no more

void logLine(const char* text)
{
    os_log(OS_LOG_DEFAULT, "trck-vhs: %{public}s", text);
}

bool usable(const OFX::Image* img)
{
    if (!img)
        return false;
    const OfxRectI b = img->getBounds();
    return b.x2 > b.x1 && b.y2 > b.y1
        && img->getPixelDepth() == OFX::eBitDepthFloat
        && img->getPixelComponents() == OFX::ePixelComponentRGBA;
}

// ------------------------------------------------------------------ the effect

class TrckVhsPlugin : public OFX::ImageEffect
{
public:
    explicit TrckVhsPlugin(OfxImageEffectHandle p_Handle);

    virtual void render(const OFX::RenderArguments& p_Args);
    virtual bool isIdentity(const OFX::IsIdentityArguments& p_Args, OFX::Clip*& p_IdentityClip,
                            double& p_IdentityTime);

private:
    VhsSettings settingsAt(double p_Time);

    OFX::Clip* m_DstClip;
    OFX::Clip* m_FromClip;
    OFX::Clip* m_ToClip;

    OFX::DoubleParam* m_Transition;
    std::vector<OFX::DoubleParam*> m_Doubles;
    std::vector<OFX::IntParam*> m_Ints;
};

TrckVhsPlugin::TrckVhsPlugin(OfxImageEffectHandle p_Handle)
    : ImageEffect(p_Handle)
{
    m_DstClip = fetchClip(kOfxImageEffectOutputClipName);
    m_FromClip = fetchClip(kOfxImageEffectTransitionSourceFromClipName);
    m_ToClip = fetchClip(kOfxImageEffectTransitionSourceToClipName);
    m_Transition = fetchDoubleParam(kOfxImageEffectTransitionParamName);
    for (const DoubleRow& r : kDoubles) m_Doubles.push_back(fetchDoubleParam(r.name));
    for (const IntRow& r : kInts)       m_Ints.push_back(fetchIntParam(r.name));
}

VhsSettings TrckVhsPlugin::settingsAt(double p_Time)
{
    VhsSettings s;
    s.progress = m_Transition->getValueAtTime(p_Time);
    for (size_t i = 0; i < countOf(kDoubles); ++i)
        s.*(kDoubles[i].field) = m_Doubles[i]->getValueAtTime(p_Time);
    for (size_t i = 0; i < countOf(kInts); ++i)
        s.*(kInts[i].field) = m_Ints[i]->getValueAtTime(p_Time);
    s.frame = (int)std::floor(p_Time);
    return s;
}

// The ends of the transition are the clips themselves: hand them straight
// back instead of rendering a frame that would come out the same.
bool TrckVhsPlugin::isIdentity(const OFX::IsIdentityArguments& p_Args, OFX::Clip*& p_IdentityClip,
                               double& p_IdentityTime)
{
    const double t = m_Transition->getValueAtTime(p_Args.time);
    if (t <= 0.0 && m_FromClip && m_FromClip->isConnected())
    {
        p_IdentityClip = m_FromClip;
        p_IdentityTime = p_Args.time;
        return true;
    }
    if (t >= 1.0 && m_ToClip && m_ToClip->isConnected())
    {
        p_IdentityClip = m_ToClip;
        p_IdentityTime = p_Args.time;
        return true;
    }
    return false;
}

void TrckVhsPlugin::render(const OFX::RenderArguments& p_Args)
{
    if (m_DstClip->getPixelDepth() != OFX::eBitDepthFloat
        || m_DstClip->getPixelComponents() != OFX::ePixelComponentRGBA)
        OFX::throwSuiteStatusException(kOfxStatErrUnsupported);

    std::unique_ptr<OFX::Image> dst(m_DstClip->fetchImage(p_Args.time));
    if (!dst)
        OFX::throwSuiteStatusException(kOfxStatFailed);
    std::unique_ptr<OFX::Image> from, to;
    if (m_FromClip && m_FromClip->isConnected())
        from.reset(m_FromClip->fetchImage(p_Args.time));
    if (m_ToClip && m_ToClip->isConnected())
        to.reset(m_ToClip->fetchImage(p_Args.time));

    const OfxRectI db = dst->getBounds();
    const int width = db.x2 - db.x1, height = db.y2 - db.y1;
    if (width <= 0 || height <= 0)
        return;

    // a missing side stands in for the other one, so a transition at the
    // very start or end of the timeline still renders
    OFX::Image* a = usable(from.get()) ? from.get() : (usable(to.get()) ? to.get() : nullptr);
    OFX::Image* b = usable(to.get()) ? to.get() : a;
    if (!a)
        OFX::throwSuiteStatusException(kOfxStatFailed);
    const OfxRectI ab = a->getBounds(), bb = b->getBounds();
    const int aw = ab.x2 - ab.x1, ah = ab.y2 - ab.y1;
    const int bw = bb.x2 - bb.x1, bh = bb.y2 - bb.y1;

    const VhsSettings s = settingsAt(p_Args.time);
    // OpenFX images are stored bottom row first
    const VhsParams p = vhs_make_params(s, width, height, aw, ah, bw, bh, true);

    if (gLogBudget.fetch_sub(1) > 0)
    {
        char line[256];
        snprintf(line, sizeof(line),
                 "render time=%.3f progress=%.4f env=%.3f roll=%.3f %dx%d from=%dx%d to=%dx%d "
                 "scale=%.3f metal=%d",
                 p_Args.time, s.progress, p.env, p.rollOffset, width, height, aw, ah, bw, bh,
                 p_Args.renderScale.x, (int)p_Args.isEnabledMetalRender);
        logLine(line);
    }

    if (p_Args.isEnabledMetalRender)
    {
        std::string err;
        if (!VhsRenderMetal(p_Args.pMetalCmdQ, p, a->getPixelData(), b->getPixelData(),
                            dst->getPixelData(), err))
        {
            logLine(("metal render failed: " + err).c_str());
            OFX::throwSuiteStatusException(kOfxStatFailed);
        }
        return;
    }

    // CPU: the host's memory, as tightly packed rows of RGBA float
    const int px = 4 * (int)sizeof(float);
    if (dst->getRowBytes() != width * px || a->getRowBytes() != aw * px || b->getRowBytes() != bw * px)
        OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
    vhs_render_cpu(p, static_cast<const float*>(a->getPixelData()),
                   static_cast<const float*>(b->getPixelData()),
                   static_cast<float*>(dst->getPixelData()));
}

} // namespace

// ---------------------------------------------------------------- the factory

using namespace OFX;

static void defineClipsAndParams(OFX::ImageEffectDescriptor& p_Desc);

TrckVhsFactory::TrckVhsFactory()
    : OFX::PluginFactoryHelper<TrckVhsFactory>(kPluginIdentifier, kPluginVersionMajor, kPluginVersionMinor)
{
}

void TrckVhsFactory::describe(OFX::ImageEffectDescriptor& p_Desc)
{
    logLine("describe");
    p_Desc.setLabels(kPluginName, kPluginName, kPluginName);
    p_Desc.setPluginGrouping(kPluginGrouping);
    p_Desc.setPluginDescription(kPluginDescription);

    p_Desc.addSupportedContext(eContextTransition);
    p_Desc.addSupportedContext(eContextGeneral);
    p_Desc.addSupportedBitDepth(eBitDepthFloat);

    p_Desc.setSingleInstance(false);
    p_Desc.setHostFrameThreading(false);
    p_Desc.setSupportsMultiResolution(false);
    p_Desc.setSupportsTiles(false);             // a torn line reads from anywhere along its row
    p_Desc.setTemporalClipAccess(false);
    p_Desc.setRenderTwiceAlways(false);
    p_Desc.setSupportsMultipleClipPARs(false);

    p_Desc.setSupportsMetalRender(true);
}

// The host drops a plugin whose description fails and does not say why, so
// each stage is logged and a failure is named before it is passed on.
void TrckVhsFactory::describeInContext(OFX::ImageEffectDescriptor& p_Desc, OFX::ContextEnum p_Context)
{
    char line[96];
    snprintf(line, sizeof(line), "describeInContext begin (context %d)", (int)p_Context);
    logLine(line);
    try
    {
        defineClipsAndParams(p_Desc);
    }
    catch (const OFX::Exception::Suite& e)
    {
        snprintf(line, sizeof(line), "describeInContext failed: suite status %d", (int)e.status());
        logLine(line);
        throw;
    }
    catch (const OFX::Exception::PropertyUnknownToHost& e)
    {
        logLine((std::string("describeInContext failed: host does not know property ") + e.what()).c_str());
        throw;
    }
    catch (const std::exception& e)
    {
        logLine((std::string("describeInContext failed: ") + e.what()).c_str());
        throw;
    }
    catch (...)
    {
        logLine("describeInContext failed: unknown exception");
        throw;
    }
    logLine("describeInContext ok");
}

static void defineClipsAndParams(OFX::ImageEffectDescriptor& p_Desc)
{
    const char* const sources[] = { kOfxImageEffectTransitionSourceFromClipName,
                                    kOfxImageEffectTransitionSourceToClipName };
    for (const char* name : sources)
    {
        ClipDescriptor* clip = p_Desc.defineClip(name);
        clip->addSupportedComponent(ePixelComponentRGBA);
        clip->setTemporalClipAccess(false);
        clip->setSupportsTiles(false);
        clip->setIsMask(false);
    }

    ClipDescriptor* dstClip = p_Desc.defineClip(kOfxImageEffectOutputClipName);
    dstClip->addSupportedComponent(ePixelComponentRGBA);
    dstClip->setSupportsTiles(false);

    PageParamDescriptor* page = p_Desc.definePageParam("Controls");

    // the mandated progress parameter: the host drives it, after its own
    // start, end, reverse and ease settings
    {
        DoubleParamDescriptor* d = p_Desc.defineDoubleParam(kOfxImageEffectTransitionParamName);
        d->setLabels("Transition", "Transition", "Transition");
        d->setHint("Progress through the transition.");
        d->setDefault(0.0);
        d->setRange(0.0, 1.0);
        d->setDisplayRange(0.0, 1.0);
        d->setDoubleType(eDoubleTypeScale);
        page->addChild(*d);
    }

    const VhsSettings defaults;
    for (const auto& g : kGroups)
    {
        GroupParamDescriptor* group = p_Desc.defineGroupParam(g[0]);
        group->setLabels(g[1], g[1], g[1]);
        group->setOpen(strcmp(g[0], "grpTransition") == 0);
        page->addChild(*group);

        for (const IntRow& r : kInts)
        {
            if (strcmp(r.group, g[0]) != 0) continue;
            IntParamDescriptor* i = p_Desc.defineIntParam(r.name);
            i->setLabels(r.label, r.label, r.label);
            i->setHint(r.hint);
            i->setDefault(defaults.*(r.field));
            i->setRange(r.lo, r.hi);
            i->setDisplayRange(r.lo, r.hi);
            i->setParent(*group);
            page->addChild(*i);
        }
        for (const DoubleRow& r : kDoubles)
        {
            if (strcmp(r.group, g[0]) != 0) continue;
            DoubleParamDescriptor* d = p_Desc.defineDoubleParam(r.name);
            d->setLabels(r.label, r.label, r.label);
            d->setHint(r.hint);
            d->setDefault(defaults.*(r.field));
            d->setRange(r.lo, r.hi);
            d->setDisplayRange(r.lo, r.hi);
            d->setIncrement(r.step);
            d->setParent(*group);
            page->addChild(*d);
        }
    }
}

ImageEffect* TrckVhsFactory::createInstance(OfxImageEffectHandle p_Handle, ContextEnum)
{
    logLine("createInstance");
    return new TrckVhsPlugin(p_Handle);
}

void OFX::Plugin::getPluginIDs(PluginFactoryArray& p_FactoryArray)
{
    static TrckVhsFactory factory;
    p_FactoryArray.push_back(&factory);
}
