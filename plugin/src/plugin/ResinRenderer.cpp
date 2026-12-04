#include "plugin/ResinRenderer.h"
#include "plugin/Layout.h"

#include <algorithm>
#include <cmath>

namespace gssvis
{
using namespace juce::gl;

namespace
{
// The light (VisualModel's lightAt) in GLSL.
const char* lightGlsl = R"(
vec3 lightAt (float u)
{
    u = clamp (u, 0.0, 1.0) * 5.0;
    vec3 s0 = vec3 (255.0, 200.0, 148.0) / 255.0, s1 = vec3 (255.0, 216.0, 183.0) / 255.0, s2 = vec3 (255.0, 235.0, 218.0) / 255.0;
    vec3 s3 = vec3 (255.0, 254.0, 250.0) / 255.0, s4 = vec3 (224.0, 233.0, 255.0) / 255.0, s5 = vec3 (203.0, 220.0, 255.0) / 255.0;
    if (u < 1.0) return mix (s0, s1, u);
    if (u < 2.0) return mix (s1, s2, u - 1.0);
    if (u < 3.0) return mix (s2, s3, u - 2.0);
    if (u < 4.0) return mix (s3, s4, u - 3.0);
    return mix (s4, s5, u - 4.0);
}
)";

// The two looks (2026-11-14, UI_PLAN decision 17: in the light look what shines is ink). `ink` 0: the
// dark look, light is added (alpha 0, premultiplied). 1: the light look, the same light laid as ink
// (it covers): lit() for light in the layers' colours (warm white to cool white: its hue kept, cubed
// and darkened, which lands on the ink ramp, ochre to indigo); mark() for a control's light, given
// in the theme's own colour (ink already in the light look).
const char* inkGlsl = R"(
uniform float ink;
vec4 lit (vec3 l)
{
    if (ink < 0.5) return vec4 (l, 0.0);
    float m = max (l.r, max (l.g, l.b));
    if (m <= 1.0e-5) return vec4 (0.0);
    float a = 1.0 - exp (-1.7 * m);
    vec3 hue = l / m;
    vec3 c = hue * hue * hue;
    c = mix (vec3 (dot (c, vec3 (0.3, 0.59, 0.11))), c, 0.8) * 0.32;  // (ochre and indigo, not orange and blue)
    return vec4 (c * a, a);
}
vec4 mark (vec3 tint, float amount)  // (not 'colour': the fragment shaders' output has that name)
{
    if (ink < 0.5) return vec4 (tint * amount, 0.0);
    float a = 1.0 - exp (-1.7 * max (amount, 0.0));
    return vec4 (tint * a, a);
}
)";

// Quads of light (beams, footprints): position (NDC), local (-1..1 across), colour (rgb, a the
// level), weights (glow, beam field, grain field, profile).
const char* lightVertex = R"(#version 150
in vec2 position;
in vec2 local;
in vec4 colour;
in vec4 weights;
out vec2 vLocal;
out vec4 vColour;
out vec4 vWeights;
void main()
{
    vLocal = local;
    vColour = colour;
    vWeights = weights;
    gl_Position = vec4 (position, 0.0, 1.0);
}
)";
const char* lightFragment = R"(#version 150
in vec2 vLocal;
in vec4 vColour;
in vec4 vWeights;
out vec4 glow;
out vec4 field;
INKLOOK
void main()
{
    float lx = vLocal.x, ly = vLocal.y, mode = vWeights.w;
    float e, g;
    if (mode < 0.5)        // a footprint: an ellipse
    {
        e = exp (-(lx * lx + ly * ly) * 1.4);
        g = exp (-(lx * lx + ly * ly) * 2.0);
    }
    else if (mode < 1.5)   // across only: a beam's faint part, an attack
    {
        e = exp (-0.5 * lx * lx / 0.81);
        g = e;
    }
    else if (mode < 2.5)   // a beam in its layer's range: brighter in the middle
    {
        e = exp (-0.5 * lx * lx / 0.81) * (1.0 - smoothstep (0.85, 1.0, abs (ly)));
        g = exp (-lx * lx) * max (0.0, 1.0 - 0.55 * ly * ly);
    }
    else if (mode < 3.5)   // a core line: flat across, its ends faded
    {
        e = smoothstep (-1.0, -0.6, ly) * (1.0 - smoothstep (0.6, 1.0, ly));
        g = e;
    }
    else if (mode < 4.5)   // a mote (ART_DIRECTION §6): the sample's radial steps, 1 at the middle, 0.3 at 0.45, 0 at the edge
    {
        float r = length (vec2 (lx, ly));
        g = r < 0.45 ? mix (1.0, 0.3, r / 0.45) : mix (0.3, 0.0, clamp ((r - 0.45) / 0.55, 0.0, 1.0));
        e = 0.0;
    }
    else if (mode < 5.5)   // a grain's rim: the beads at its edge (faint inside, most just outside)
    {
        float r = length (vec2 (lx, ly));
        e = r < 1.0 ? 0.1 + 0.9 * exp (-(r - 1.0) * (r - 1.0) / 0.02) : exp (-(r - 1.0) * (r - 1.0) / 0.09);
        g = 0.0;
    }
    else if (mode < 6.5)   // a core line along x: flat across, its ends faded
    {
        e = smoothstep (-1.0, -0.6, lx) * (1.0 - smoothstep (0.6, 1.0, lx));
        g = e;
    }
    else if (mode < 7.5)   // (the room) a ray from its source to the floor: soft across, brighter low down
    {
        e = exp (-lx * lx * 2.5) * (0.15 + 0.85 * smoothstep (-1.0, 1.0, ly));
        g = e;
    }
    else                   // (the room) a cone's body: brighter low down
    {
        g = pow (clamp (ly * 0.5 + 0.5, 0.0, 1.0), 1.6);
        e = 0.3 * g;
    }
    glow = lit (vColour.rgb * vColour.a * g * vWeights.x);
    field = vec4 (vColour.a * e * vWeights.y, vColour.a * e * vWeights.z, 0.0, 0.0);
}
)";

// Textured quads: position (NDC), uv.
const char* quadVertex = R"(#version 150
in vec2 position;
in vec2 uv;
out vec2 vUv;
void main()
{
    vUv = uv;
    gl_Position = vec4 (position, 0.0, 1.0);
}
)";
const char* copyFragment = R"(#version 150
uniform sampler2D source;
uniform float gain;
in vec2 vUv;
out vec4 colour;
void main()
{
    colour = texture (source, vUv) * gain;
}
)";
// The motes on the screen within a window: sampled where they are (screen uv), as the window
// shows its light, softly exposed.
const char* motesFragment = R"(#version 150
uniform sampler2D motes;
uniform vec2 viewport;
uniform float brightness, saturation, tintAmount;
uniform vec3 tint;
uniform vec4 slab;   // (device px, y up; with bare: the motes fade towards its edges as its light does)
uniform float bare;
out vec4 colour;
INKLOOK
void main()
{
    vec3 m = texture (motes, gl_FragCoord.xy / viewport).rgb;
    vec2 q = (gl_FragCoord.xy - 0.5 * (slab.xy + slab.zw)) / max (vec2 (1.0), 0.5 * (slab.zw - slab.xy));
    float fade = mix (1.0, (1.0 - smoothstep (0.45, 1.0, abs (q.x))) * (1.0 - smoothstep (0.4, 1.0, abs (q.y))), bare);
    float l = dot (m, vec3 (0.3, 0.59, 0.11));
    m = mix (vec3 (l), m, saturation);
    m = mix (m, tint * l, tintAmount);
    colour = lit ((1.0 - exp (-m)) * brightness * fade);
}
)";
const char* blurFragment = R"(#version 150
uniform sampler2D source;
uniform vec2 step;
uniform float sigma;
in vec2 vUv;
out vec4 colour;
void main()
{
    vec4 sum = vec4 (0.0);
    float total = 0.0;
    for (int i = -6; i <= 6; ++i)
    {
        float w = exp (-0.5 * float (i * i) / (sigma * sigma));
        sum += texture (source, vUv + step * float (i)) * w;
        total += w;
    }
    colour = sum / total;
}
)";
// The spectrum's glow in the resin (as the beads' lines, softer): vUv across the plot, y 0 at
// its bottom.
const char* strandsFragment = R"(#version 150
uniform sampler2D spectrum;
uniform float noteBottom, noteTop, noteLow, rows, pxPerSemitone, intensity;
in vec2 vUv;
out vec4 glow;
out vec4 field;
LIGHT
void main()
{
    float note = noteBottom + vUv.y * (noteTop - noteBottom);
    float nearest = floor (note + 0.5);
    float row = nearest - noteLow;
    float level = (row < 0.0 || row >= rows) ? 0.0 : texture (spectrum, vec2 (vUv.x, (row + 0.5) / rows)).r;
    float shown = pow (clamp ((level - 0.45) / 0.55, 0.0, 1.0), 1.3);
    float dy = (note - nearest) * pxPerSemitone;
    glow = vec4 (lightAt (vUv.y) * shown * exp (-0.5 * dy * dy / 1.5) * intensity, 0.0);
    field = vec4 (0.0);
}
)";
// The slab: body, shadow, the diffused light, grain, sheen, inner shadow, rim, edge.
const char* slabFragment = R"(#version 150
uniform vec2 viewport;
uniform vec4 slab;          // device px, y up: x0, y0 (bottom), x1, y1 (top)
uniform float radius, k;    // corner radius (device px); device px per design px
uniform float bandTopX, slope, sheenR, glintOn;
uniform sampler2D glow, blur1, blur2, blur3;
uniform vec4 weights;
uniform vec3 background;
uniform float dim, bare;
uniform float brightness, saturation, tintAmount;
uniform vec3 tint;
in vec2 vUv;
out vec4 colour;
INKLOOK
float sdRound (vec2 p, vec2 b, float r)
{
    vec2 q = abs (p) - b + r;
    return length (max (q, 0.0)) + min (max (q.x, q.y), 0.0) - r;
}
float hash (vec2 p)
{
    return fract (sin (dot (p, vec2 (12.9898, 78.233))) * 43758.5453);
}
void main()
{
    vec2 p = gl_FragCoord.xy;
    vec2 c = 0.5 * (slab.xy + slab.zw), h = 0.5 * (slab.zw - slab.xy);
    float d = sdRound (p - c, h, radius);
    float ds = sdRound (p - (c + vec2 (0.0, -6.0 * k)), h - vec2 (6.0 * k, 0.0), radius + 2.0 * k);
    float shadow = 0.7 * (1.0 - smoothstep (-10.0 * k, 10.0 * k, ds));
    float frame = 1.0 - bare;  // (bare: no body, rim or shadow)
    vec3 outside = background * (1.0 - shadow * mix (1.0, 0.2, ink) * frame);
    float inside = clamp (0.5 - d, 0.0, 1.0);
    float fromTop = slab.w - p.y;
    float t = clamp (fromTop / (slab.w - slab.y), 0.0, 1.0);
    vec3 col = mix (mix (vec3 (0.0745, 0.0745, 0.0902), vec3 (0.871, 0.859, 0.835), ink), mix (vec3 (0.0431, 0.0431, 0.0510), vec3 (0.82, 0.804, 0.776), ink), t);
    col = mix (background, col, frame);
    vec2 q = (p - c) / h;
    float fade = mix (1.0, (1.0 - smoothstep (0.45, 1.0, abs (q.x))) * (1.0 - smoothstep (0.4, 1.0, abs (q.y))), bare);
    vec2 uv = p / viewport;
    vec3 light = texture (glow, uv).rgb * weights.x + texture (blur1, uv).rgb * weights.y + texture (blur2, uv).rgb * weights.z
               + texture (blur3, uv).rgb * weights.w;
    float ll = dot (light, vec3 (0.3, 0.59, 0.11));
    light = mix (vec3 (ll), light, saturation);
    light = mix (light, tint * ll, tintAmount);
    vec4 laid = lit ((1.0 - exp (-light)) * brightness * mix (1.0, 0.75, ink) * fade);  // exposed softly: bright light stays light, not a flat white
    col = col * (1.0 - laid.a) + laid.rgb;
    float n = hash (floor (p)), n2 = hash (floor (p) + 17.0);
    col = mix (col, vec3 (n < 0.5 ? 0.0 : 1.0), n2 * 16.0 / 255.0 * 0.6 * frame);
    float lineX = bandTopX + fromTop * slope;
    float across = (p.x - lineX) / sqrt (1.0 + slope * slope);
    float s = clamp (across / (2.0 * sheenR) + 0.5, 0.0, 1.0);
    float sheen = s < 0.42 ? mix (0.0, 0.025, s / 0.42) : s < 0.5 ? mix (0.025, 0.06, (s - 0.42) / 0.08)
                : s < 0.56 ? mix (0.06, 0.02, (s - 0.5) / 0.06) : mix (0.02, 0.0, (s - 0.56) / 0.44);
    col += vec3 (sheen * glintOn * frame);
    col *= 1.0 - mix (0.4, 0.2, ink) * frame * clamp (1.0 - fromTop / (22.0 * k), 0.0, 1.0);
    float width = slab.z - slab.x;
    float ec = clamp ((bandTopX - slab.x) / width, 0.12, 0.88);
    float fx = (p.x - slab.x) / width;
    float rim = fx < ec - 0.1 ? mix (0.03, 0.08, clamp (fx / (ec - 0.1), 0.0, 1.0))
              : fx < ec ? mix (0.08, 0.5, (fx - (ec - 0.1)) / 0.1)
              : fx < ec + 0.1 ? mix (0.5, 0.08, (fx - ec) / 0.1)
              : mix (0.08, 0.03, clamp ((fx - (ec + 0.1)) / max (0.01, 1.0 - (ec + 0.1)), 0.0, 1.0));
    float margin = 10.0 * k / width;
    col += vec3 ((fromTop < k && fx > margin && fx < 1.0 - margin) ? mix (0.07, rim, glintOn) * frame : 0.0);
    col += vec3 (0.05 * (1.0 - smoothstep (0.0, 1.0, abs (d + 0.5))) + 0.03 * (1.0 - smoothstep (0.0, 1.0, abs (d + 2.5 * k)))) * frame;
    col = mix (col * (1.0 - dim * 0.6), mix (col, background, dim * 0.5), ink);
    colour = vec4 (mix (outside, col, max (inside, bare)), 1.0);
}
)";
// A track's strip (2026-11-21, StripLight): its well, cut in (its floor from its top to its bottom,
// the shadow under its upper edge and along its rim, its lower lip catching the light), the
// diffused light in it. Premultiplied, over what is there.
const char* wellFragment = R"(#version 150
uniform vec2 viewport;
uniform vec4 rect;          // device px, y up: x0, y0 (bottom), x1, y1 (top)
uniform float radius, k, alpha;
uniform vec3 hi, lo, shade;
uniform vec3 weights;
uniform sampler2D glow, blur1, blur2;
in vec2 vUv;
out vec4 colour;
INKLOOK
float sdRound (vec2 p, vec2 b, float r)
{
    vec2 q = abs (p) - b + r;
    return length (max (q, 0.0)) + min (max (q.x, q.y), 0.0) - r;
}
void main()
{
    vec2 p = gl_FragCoord.xy;
    vec2 c = 0.5 * (rect.xy + rect.zw), h = 0.5 * (rect.zw - rect.xy);
    float d = sdRound (p - c, h, radius);
    float inside = clamp (0.5 - d, 0.0, 1.0);
    float lip = clamp (0.5 - sdRound (p - (c + vec2 (0.0, -k)), h, radius), 0.0, 1.0) * (1.0 - inside) * 0.05;
    float fromTop = rect.w - p.y;
    vec3 col = mix (hi, lo, clamp (fromTop / max (1.0, rect.w - rect.y), 0.0, 1.0));
    col = mix (col, shade, 0.95 * clamp (1.0 - fromTop / (5.0 * k), 0.0, 1.0));
    col = mix (col, shade, 0.6 * (1.0 - smoothstep (0.0, k, -d)));
    vec2 uv = p / viewport;
    vec3 light = texture (glow, uv).rgb * weights.x + texture (blur1, uv).rgb * weights.y + texture (blur2, uv).rgb * weights.z;
    vec4 laid = lit (1.0 - exp (-light));
    col = col * (1.0 - laid.a) + laid.rgb;
    colour = (vec4 (col * inside, inside) + vec4 (lip)) * alpha;
}
)";
// A clip's waveform on a strip: vUv.x along the sample (its share), y 0 at the bottom .. 1 at the
// top of where it lies; the sample's least and most a column in `wave`, scaled by `gain` (each
// sample by its own loudest point). In the track's colour, and lit by the light that falls on it.
const char* waveFragment = R"(#version 150
uniform sampler2D wave;
uniform sampler2D glow, blur1;
uniform vec2 viewport;
uniform float gain, alpha, litAmount, fade;
uniform vec3 tint;
in vec2 vUv;
out vec4 colour;
INKLOOK
void main()
{
    vec2 mm = texture (wave, vec2 (vUv.x, 0.5)).rg * gain;
    float v = vUv.y * 2.0 - 1.0;
    float aa = max (fwidth (v), 1.0e-4);
    float top = max (clamp (mm.g, 0.0, 1.0), 0.5 * aa), bottom = min (clamp (mm.r, -1.0, 0.0), -0.5 * aa);
    float mask = clamp ((top - v) / aa + 0.5, 0.0, 1.0) * clamp ((v - bottom) / aa + 0.5, 0.0, 1.0);
    vec2 uv = gl_FragCoord.xy / viewport;
    vec3 light = texture (glow, uv).rgb * 0.5 + texture (blur1, uv).rgb * 0.9;
    vec4 laid = lit ((1.0 - exp (-light)) * litAmount);
    colour = vec4 (tint * alpha * (1.0 - laid.a) + laid.rgb, alpha + laid.a * (1.0 - alpha)) * mask * fade;
}
)";
// The beads: one point each (sharp), again larger and faint (bloom), a few as stars.
const char* beadVertex = R"(#version 150
in vec2 pos;
in float strand;
in float keyLine;
in float factor;
in float phase;
in float light;
uniform vec2 viewport;
uniform vec4 plotDev;       // device px from the top left: x, y, width, height (the sample's clip)
uniform vec4 plotDesign;    // design px: its offset in the slab (x, y), width, height
uniform vec2 shown;         // the part of the sample the clip shows (shares of its length)
uniform float slabWidth, glintX, slope, sigma, amp, time, pointSize, mode, starEvery, starFrame, glintOn, bare;
uniform float brightness, saturation, tintAmount;
uniform vec3 tint;
uniform sampler2D field;
out vec3 vColour;
LIGHT
void main()
{
    float u = (pos.x - shown.x) / max (1.0e-6, shown.y - shown.x);
    vec2 dev = vec2 (plotDev.x + u * plotDev.z, plotDev.y + (1.0 - pos.y) * plotDev.w);
    vec2 uv = vec2 (dev.x / viewport.x, 1.0 - dev.y / viewport.y);
    vec2 f = texture (field, uv).rg;
    float bx = plotDesign.x + u * plotDesign.z, by = plotDesign.y + (1.0 - pos.y) * plotDesign.w;
    float d = bx - (glintX * slabWidth + by * slope);
    float gn = mix (0.2, exp (-d * d / (2.0 * sigma * sigma)), glintOn) * (0.8 + 0.2 * sin (phase + time * 2.4));
    float g = 0.1 + amp * gn;
    float v = (0.06 + strand * 0.3 + keyLine * 0.25) * g * factor
            + (f.r * (0.2 + strand * 0.9) + min (2.5, f.g) * 2.4) * (0.55 + 0.45 * min (1.0, gn * 2.0)) * factor;
    v *= brightness;
    v *= mix (1.0, (1.0 - smoothstep (0.45, 1.0, abs (u * 2.0 - 1.0))) * (1.0 - smoothstep (0.4, 1.0, abs (pos.y * 2.0 - 1.0))), bare);  // (bare: fading at the edges, as its light)
    bool show = v >= 0.012 && u >= 0.0 && u <= 1.0;
    float size = pointSize;
    vec3 base = lightAt (light);
    float bl = dot (base, vec3 (0.3, 0.59, 0.11));
    base = mix (mix (vec3 (bl), base, saturation), tint * bl, tintAmount);
    vColour = base * 1.25 * (1.0 - exp (-v));  // (as the slab's light: softly exposed)
    if (mode > 1.5)
    {
        show = show && v > 1.1 && (gl_VertexID + int (starFrame)) % int (starEvery) == 0;
        size = pointSize * 9.0;
        vColour = base * min (1.0, v - 0.6);
    }
    else if (mode > 0.5)
    {
        size = pointSize * 5.0;
        vColour *= 0.12;
    }
    gl_Position = show ? vec4 (dev.x / viewport.x * 2.0 - 1.0, 1.0 - dev.y / viewport.y * 2.0, 0.0, 1.0) : vec4 (-2.0, -2.0, 0.0, 1.0);
    gl_PointSize = size;
}
)";
const char* beadFragment = R"(#version 150
uniform float mode;
in vec3 vColour;
out vec4 colour;
INKLOOK
void main()
{
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float a = 1.0;
    if (mode > 1.5)
        a = max (exp (-abs (c.y) * 28.0) * (1.0 - abs (c.x)), exp (-abs (c.x) * 28.0) * (1.0 - abs (c.y)));
    else if (mode > 0.5)
        a = exp (-dot (c, c) * 3.0);
    colour = lit (vColour * a);
}
)";

// How lit a layer's rail is (its line and glow): as much as its grains light the window, a faint
// line at rest; breathing while split again; the hovered one lit, the others dimmed; 0 silent.
// (A soloed one: a tungsten tick over and under it.)
float railLit (const Scene::Window& w, int r) noexcept
{
    const auto& rail = w.rails[static_cast<std::size_t> (r)];
    if (rail.silent)
        return 0.0f;
    float lit = w.breathing ? 0.15f + 0.35f * rail.level : 0.15f + 0.85f * rail.level;
    if (w.highlight >= 0)
        lit = w.highlight == r ? std::max (lit, 0.95f) : lit * 0.35f;
    return lit;
}

// The controls (stage 4, ART_DIRECTION §2): one quad each, its body drawn by distance (a knob's
// resin disc, its shadow, rim, highlight and the lit arc's glow, Shape's line or Follow's dot; a
// pill; a lamp; a bead line's thumb), premultiplied. kind 0 knob, 1 hero, 2 follow, 3 pill,
// 4 lamp, 5 thumb.
const char* controlVertex = R"(#version 150
in vec2 position;
in vec2 local;
in vec4 shape;
in vec4 look;
in vec4 light;
in vec4 clip;
in float glint;
out vec2 vLocal;
out vec4 vShape;
out vec4 vLook;
out vec4 vLight;
out vec4 vClip;
out float vGlint;
void main()
{
    vLocal = local;
    vShape = shape;
    vLook = look;
    vLight = light;
    vClip = clip;
    vGlint = glint;
    gl_Position = vec4 (position, 0.0, 1.0);
}
)";
const char* controlFragment = R"(#version 150
uniform float k;
in vec2 vLocal;
in vec4 vShape;  // kind, radius (pill: half width), half height, value
in vec4 vLook;   // from, hot, dim, alpha
in vec4 vLight;  // rgb, extra
in vec4 vClip;   // device px, y up (x1 <= x0: none)
in float vGlint;
out vec4 colour;
INKLOOK
float sdRound (vec2 p, vec2 b, float r)
{
    vec2 q = abs (p) - b + r;
    return length (max (q, 0.0)) + min (max (q.x, q.y), 0.0) - r;
}
vec4 over (vec4 top, vec4 under) { return top + under * (1.0 - top.a); }
// (what is cast out throws a shadow: black in the dark, a soft warm one on the plaster)
vec4 shadowOf (float a) { return ink < 0.5 ? vec4 (0.0, 0.0, 0.0, a) : vec4 (vec3 (0.27, 0.235, 0.2) * a * 0.4, a * 0.4); }
void main()
{
    if (vClip.z > vClip.x && (gl_FragCoord.x < vClip.x || gl_FragCoord.x > vClip.z || gl_FragCoord.y < vClip.y || gl_FragCoord.y > vClip.w))
        discard;
    float kind = vShape.x, aa = 0.75 / max (k, 0.5);
    vec2 p = vLocal;
    vec4 c = vec4 (0.0);
    vec3 white = vec3 (1.0, 0.98, 0.94);
    if (kind < 2.5)
    {
        float r = vShape.y, R = r + 5.0, d = length (p);
        c = shadowOf (0.6 * (1.0 - smoothstep (R - 3.0, R + 7.0, length (p - vec2 (2.0, 5.0)))));
        float inside = 1.0 - smoothstep (R - aa, R + aa, d);
        float t = clamp (length (p - vec2 (-0.3 * r, -0.4 * r)) / (R + 5.0), 0.0, 1.0);
        vec3 body = mix (mix (vec3 (0.1137, 0.1137, 0.1333), vec3 (1.0), ink), mix (vec3 (0.0431, 0.0431, 0.051), vec3 (0.851, 0.835, 0.808), ink), t);
        c = over (vec4 (body * inside, inside), c);
        c.rgb += vec3 ((0.04 + 0.11 * vGlint) * (1.0 - clamp (length (p - vec2 (-0.35 * r, -0.55 * r)) / r, 0.0, 1.0)) * inside);
        float rim = (1.0 - smoothstep (0.0, 1.0, abs (d - (R - 0.5)))) * mix (0.28, 0.02, clamp ((p.y + R) / (2.0 * R), 0.0, 1.0));
        c.rgb += vec3 (rim);
        c.a = max (c.a, rim);
        float a = mod (atan (p.y, p.x) - 2.35619449, 6.28318531) + 2.35619449;
        float from = 2.35619449 + 4.71238898 * vLook.x, to = 2.35619449 + 4.71238898 * vShape.w;
        if (abs (to - from) > 0.01 && a >= min (from, to) && a <= max (from, to))
        {
            float dr = d - (r - 1.0);
            c = over (mark (vLight.rgb, (0.17 * exp (-dr * dr / 1.6) + 0.09 * exp (-dr * dr / 8.0) + 0.05 * exp (-dr * dr / 24.0)) * (1.0 + 0.5 * vLook.y)), c);
        }
        if (kind > 0.5 && kind < 1.5)
        {
            float ang = 1.5707963 * (1.0 - vLight.w);
            vec2 dir = vec2 (cos (ang), -sin (ang));
            float along = dot (p, dir), across = dot (p, vec2 (-dir.y, dir.x)), halfLen = 0.35 * r;  // ("half" is reserved in GLSL 1.50)
            c = over (mark (mix (white, vec3 (0.08, 0.07, 0.065), ink), mix (0.9, 2.2, ink) * (1.0 - smoothstep (0.4, 0.9, abs (across))) * (1.0 - smoothstep (0.6 * halfLen, halfLen, abs (along)))), c);
        }
        else if (kind > 1.5)
        {
            // (2026-11-30: Tune noise, in Follow's place) a comb: five teeth over a faint haze, growing with it
            float y0 = 6.0, h = 1.5 + 10.5 * vShape.w;
            vec3 pale = mix (vec3 (0.557, 0.541, 0.518), vec3 (0.32, 0.3, 0.275), ink), strong = mix (white, vec3 (0.08, 0.07, 0.065), ink);
            c = over (mark (pale, 0.45 * (1.0 - smoothstep (0.3, 0.8, abs (p.y - y0))) * (1.0 - smoothstep (8.5, 9.5, abs (p.x)))), c);
            float tooth = abs (mod (p.x + 10.0, 4.0) - 2.0);
            float teeth = (1.0 - smoothstep (0.4, 0.9, tooth)) * step (abs (p.x), 10.0) * step (y0 - h, p.y) * step (p.y, y0);
            c = over (mark (strong, mix (0.6, 1.6, ink) * (0.4 + 0.6 * vShape.w) * teeth), c);
        }
    }
    else if (kind < 3.5)
    {
        // (2026-11-30, docs/art/buttons_v3.html, the user chose D) a thin plate of glass: a body hardly
        // there (white 4.5 %, the light look a pale frost), a line of light along its top edge, a
        // hairline round it; no shadow in the dark. The mouse on it (vLook.y): a little brighter. Lit
        // (vShape.w): the light rising inside it from its foot and a ring of it (the light look: an
        // ink line at its foot).
        vec2 b = vShape.yz;
        float rr = min (7.0, b.y);
        float d = sdRound (p, b, rr);
        float inside = 1.0 - smoothstep (-aa, aa, d);
        float hot = vLook.y > 0.5 ? 1.0 : 0.0, lit = vShape.w;
        c = shadowOf (ink * 0.2 * (1.0 - smoothstep (-1.0, 1.5, sdRound (p - vec2 (0.0, 1.0), b, rr))));
        float fillA = mix (0.045 + 0.035 * hot, 0.55 + 0.3 * hot, ink) * inside;
        c = over (vec4 (vec3 (fillA), fillA), c);
        float glow = (1.0 - ink) * lit * 0.8 * smoothstep (b.y - 10.0, b.y, p.y) * inside;
        c = over (vec4 (vLight.rgb * glow, glow), c);
        float line = ink * lit * 0.9 * step (b.y - 2.0, p.y) * inside;
        c = over (vec4 (vLight.rgb * line, line), c);
        float ring = (1.0 - smoothstep (0.0, 1.0, abs (d + 0.5))) * mix (mix (0.035, 0.18, lit), 0.1, ink);
        vec3 ringC = mix (mix (vec3 (1.0), vLight.rgb, lit), vec3 (0.235, 0.196, 0.157), ink);
        c = over (vec4 (ringC * ring, ring), c);
        float edge = (1.0 - smoothstep (0.0, 1.0, abs (p.y + b.y - 1.0))) * step (abs (p.x), b.x - rr * 0.6) * mix (0.1, 1.0, ink) * inside;
        c = over (vec4 (vec3 (edge), edge), c);
    }
    else if (kind < 4.5)
    {
        // A layer's lamp: its light; silent, an unlit grey ring instead; soloed, a thin tungsten
        // ring round its light (vShape.z: 0, 1, 2).
        float r = length (p), d = r / max (1.0, vShape.y);
        float g = d < 0.35 ? mix (0.9, 0.35, d / 0.35) : mix (0.35, 0.0, clamp ((d - 0.35) / 0.65, 0.0, 1.0));
        c = mark (vLight.rgb, g * vLight.w);
        if (vShape.z > 0.5 && vShape.z < 1.5)
            c = mark (mix (vec3 (0.29, 0.282, 0.271), vec3 (0.557, 0.537, 0.51), ink), 0.9 * (1.0 - smoothstep (0.0, 0.9, abs (r - 3.2))));
        else if (vShape.z > 1.5)
            c = over (mark (mix (vec3 (1.0, 0.847, 0.718), vec3 (0.114, 0.106, 0.098), ink), 0.85 * (1.0 - smoothstep (0.0, 0.8, abs (r - 0.82 * vShape.y)))), c);
    }
    else
    {
        float g = (1.0 - smoothstep (0.4, 0.9, abs (p.x))) * (1.0 - smoothstep (0.0, 7.0, abs (p.y)));
        c = mark (vLight.rgb, g * (0.8 + 0.2 * vLook.y) + 0.22 * (1.0 - smoothstep (1.5, 2.6, abs (p.x))) * (1.0 - smoothstep (0.0, 5.0, abs (p.y))));
    }
    colour = c * vLook.w * (1.0 - 0.68 * vLook.z);
}
)";
// The controls' beads (a knob's ring, a line): a point each, the glint over the editor lighting
// them (the lit ones in their light, the rest a faint white).
const char* controlBeadVertex = R"(#version 150
in vec2 position;
in vec2 design;
in vec4 bead;   // lit, factor, hot, dim
in vec4 light;  // rgb, alpha
in vec4 clip;
uniform float bandX, slope, sigma, amp, pointSize, glintOn, inkBeads;
out vec3 vColour;
out float vAmount;
out vec4 vClip;
void main()
{
    float d = design.x - (bandX + design.y * slope);
    float g = mix (0.2, exp (-d * d / (2.0 * sigma * sigma)), glintOn);
    float v = (bead.x > 0.5 ? (0.5 + 1.4 * g) * (1.0 + 0.3 * bead.z) : 0.13 * (0.12 + amp * g)) * bead.y;
    v *= light.w * (1.0 - 0.65 * bead.w);
    vColour = bead.x > 0.5 ? light.rgb : mix (vec3 (1.0), vec3 (0.157, 0.137, 0.118), inkBeads);  // (not lit: a faint white; in the light look, dust)
    vAmount = min (v, 1.5);
    vClip = clip;
    gl_Position = vec4 (position, 0.0, 1.0);
    gl_PointSize = pointSize;
}
)";
const char* controlBeadFragment = R"(#version 150
in vec3 vColour;
in float vAmount;
in vec4 vClip;
out vec4 colour;
INKLOOK
void main()
{
    if (vClip.z > vClip.x && (gl_FragCoord.x < vClip.x || gl_FragCoord.x > vClip.z || gl_FragCoord.y < vClip.y || gl_FragCoord.y > vClip.w))
        discard;
    colour = mark (vColour, vAmount);
}
)";

juce::String withLight (const char* source)
{
    return juce::String (source).replace ("INKLOOK", inkGlsl).replace ("LIGHT", lightGlsl);
}

// The motes' light (tuned against the approved sample): their glow, their core line, and how
// much of them goes into the resin's diffused light (their bloom).
constexpr float moteGlow = 0.2f, moteLine = 0.35f, moteBloom = 0.25f;
// The tracks' strips' light (2026-11-21, docs/art/strip_polish.html at "light" 0.5, the user's): a
// playhead's line and the soft light round it, a grain's soft light and its bright middle, and how
// much of the light that falls on a waveform shows on it.
constexpr float stripLine = 0.9f, stripBeam = 0.07f, stripGrainGlow = 0.2f, stripGrainCore = 0.9f, stripOnWave = 0.6f;

// A window's look (its sample's share) for a program with the brightness / saturation / tint
// uniforms.
void setLook (GLuint id, const WindowLight& look)
{
    glUniform1f (glGetUniformLocation (id, "brightness"), look.brightness);
    glUniform1f (glGetUniformLocation (id, "saturation"), look.saturation);
    glUniform1f (glGetUniformLocation (id, "tintAmount"), look.tintAmount);
    glUniform3f (glGetUniformLocation (id, "tint"), look.tint.r, look.tint.g, look.tint.b);
}
} // namespace

struct ResinRenderer::Gpu
{
    explicit Gpu (juce::OpenGLContext& c) : context (c) {}
    juce::OpenGLContext& context;
    std::unique_ptr<juce::OpenGLShaderProgram> light, copy, blur, strands, slab, beads, motes, controls, controlBeads, well, wave;
    GLuint vao = 0, dynamicVbo = 0;
    GLuint black = 0;  // a 1 x 1 black texture: what the afterglow's fade samples (never the buffer it draws into)
    struct Target
    {
        GLuint fbo = 0;
        GLuint tex[2] {};
        int w = 0, h = 0, count = 1;
    };
    Target lightTarget;                  // glow + field, half the viewport
    Target moteTarget;                   // the motes and their afterglow, the whole viewport (kept frame to frame)
    std::array<Target, 3> level {}, temp {};  // the blurs, and their halves (horizontal pass)
    struct WindowGpu
    {
        GLuint beadVbo = 0, spectrum = 0;
        GLsizei beadCount = 0;
        // What was uploaded, held (so no other object can take its address while it is the key).
        std::shared_ptr<const void> beadsKey, overviewKey;
    };
    std::array<WindowGpu, 2 * Scene::maxPieces> windows {};  // [window x maxPieces + piece]
    // The strips' waveforms: each sample's least and most a column, and what its loudest point scales to 1.
    struct WaveGpu
    {
        GLuint tex = 0;
        float gain = 1.0f;
        std::shared_ptr<const void> key;
    };
    std::array<WaveGpu, 2 * gss::maxPieces> waves {};        // [strip x maxPieces + its nth waveform]
    std::vector<float> vertices;
    int viewportW = 0, viewportH = 0;
};

namespace
{
void deleteTarget (ResinRenderer* /*unused*/, GLuint& fbo, GLuint* tex, int count)
{
    if (fbo != 0)
        glDeleteFramebuffers (1, &fbo);
    glDeleteTextures (count, tex);
    fbo = 0;
    for (int i = 0; i < count; ++i)
        tex[i] = 0;
}
} // namespace

ResinRenderer::ResinRenderer() = default;
ResinRenderer::~ResinRenderer() = default;

void ResinRenderer::fail (const juce::String& why)
{
    {
        const std::lock_guard<std::mutex> lock (reasonLock);
        if (reason.isEmpty())
            reason = why;
    }
    failure.store (true);
}

juce::String ResinRenderer::failureReason() const
{
    const std::lock_guard<std::mutex> lock (reasonLock);
    return reason;
}

void ResinRenderer::setScene (const Scene& next)
{
    const std::lock_guard<std::mutex> lock (sceneLock);
    pending = next;
    fresh = true;
}

bool ResinRenderer::takeSnapshot (juce::Image& out)
{
    const std::lock_guard<std::mutex> lock (snapshotLock);
    if (! snapshot.isValid())
        return false;
    out = snapshot;
    snapshot = {};
    return true;
}

void ResinRenderer::newOpenGLContextCreated()
{
    if (context == nullptr)
    {
        fail ("no context");
        return;
    }
    const auto version = context->getVersion();
    if (version.major < 3 || (version.major == 3 && version.minor < 2))
    {
        fail ("OpenGL " + juce::String (version.major) + "." + juce::String (version.minor) + " (3.2 needed)");
        return;
    }
    context->setSwapInterval (1);  // a frame per display refresh (continuous repainting would otherwise run unbounded)
    gpu = std::make_unique<Gpu> (*context);
    const auto build = [this] (std::unique_ptr<juce::OpenGLShaderProgram>& program, const juce::String& vertex, const juce::String& fragment,
                               std::initializer_list<const char*> attributes, std::initializer_list<const char*> outputs) {
        program = std::make_unique<juce::OpenGLShaderProgram> (*context);
        if (! program->addVertexShader (vertex) || ! program->addFragmentShader (fragment.replace ("INKLOOK", inkGlsl)))
        {
            fail ("shader: " + program->getLastError());
            return false;
        }
        GLuint index = 0;
        for (const char* name : attributes)
            glBindAttribLocation (program->getProgramID(), index++, name);
        GLuint out = 0;
        for (const char* name : outputs)
            glBindFragDataLocation (program->getProgramID(), out++, name);
        if (! program->link())
        {
            fail ("link: " + program->getLastError());
            return false;
        }
        return true;
    };
    const bool ok = build (gpu->light, lightVertex, lightFragment, { "position", "local", "colour", "weights" }, { "glow", "field" })
                 && build (gpu->copy, quadVertex, copyFragment, { "position", "uv" }, { "colour" })
                 && build (gpu->blur, quadVertex, blurFragment, { "position", "uv" }, { "colour" })
                 && build (gpu->strands, quadVertex, withLight (strandsFragment), { "position", "uv" }, { "glow", "field" })
                 && build (gpu->slab, quadVertex, slabFragment, { "position", "uv" }, { "colour" })
                 && build (gpu->beads, withLight (beadVertex), beadFragment, { "pos", "strand", "keyLine", "factor", "phase", "light" }, { "colour" })
                 && build (gpu->motes, quadVertex, motesFragment, { "position", "uv" }, { "colour" })
                 && build (gpu->controls, controlVertex, controlFragment, { "position", "local", "shape", "look", "light", "clip", "glint" }, { "colour" })
                 && build (gpu->controlBeads, controlBeadVertex, controlBeadFragment, { "position", "design", "bead", "light", "clip" }, { "colour" })
                 && build (gpu->well, quadVertex, wellFragment, { "position", "uv" }, { "colour" })
                 && build (gpu->wave, quadVertex, waveFragment, { "position", "uv" }, { "colour" });
    if (! ok)
        return;
    glGenVertexArrays (1, &gpu->vao);
    gpuTiming = (version.major > 3 || (version.major == 3 && version.minor >= 3) || juce::OpenGLHelpers::isExtensionSupported ("GL_ARB_timer_query"))
             && glGetQueryObjectui64v != nullptr && glGenQueries != nullptr;
    if (gpuTiming)
        glGenQueries (static_cast<GLsizei> (timeQueries.size()), timeQueries.data());
    queriesIssued = queryAt = 0;
    appliedQuality = -1;
    lastGovernorFrame = 0.0;
    governor.reset (juce::Time::getMillisecondCounterHiRes() * 0.001);  // (a new context: its first frames slow again)
    if (const auto fixed = juce::SystemStats::getEnvironmentVariable ("GSS_VIEW_QUALITY", {}).trim();
        fixed.isNotEmpty() && fixed.containsOnly ("0123456789"))
        governor.force (fixed.getIntValue());
    glGenBuffers (1, &gpu->dynamicVbo);
    glGenTextures (1, &gpu->black);
    glBindTexture (GL_TEXTURE_2D, gpu->black);
    const float none[4] { 0.0f, 0.0f, 0.0f, 0.0f };
    glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, none);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

void ResinRenderer::openGLContextClosing()
{
    if (gpu == nullptr)
        return;
    deleteTarget (this, gpu->lightTarget.fbo, gpu->lightTarget.tex, 2);
    deleteTarget (this, gpu->moteTarget.fbo, gpu->moteTarget.tex, 1);
    for (auto* set : { &gpu->level, &gpu->temp })
        for (auto& t : *set)
            deleteTarget (this, t.fbo, t.tex, 1);
    for (auto& w : gpu->windows)
    {
        if (w.beadVbo != 0)
            glDeleteBuffers (1, &w.beadVbo);
        if (w.spectrum != 0)
            glDeleteTextures (1, &w.spectrum);
    }
    for (auto& w : gpu->waves)
        if (w.tex != 0)
            glDeleteTextures (1, &w.tex);
    if (gpu->dynamicVbo != 0)
        glDeleteBuffers (1, &gpu->dynamicVbo);
    if (gpu->black != 0)
        glDeleteTextures (1, &gpu->black);
    if (gpu->vao != 0)
        glDeleteVertexArrays (1, &gpu->vao);
    if (gpuTiming)
        glDeleteQueries (static_cast<GLsizei> (timeQueries.size()), timeQueries.data());
    gpuTiming = false;
    gpu.reset();
}

void ResinRenderer::drawControls (const Scene& s, int W, int H, float k, const std::function<juce::Point<float> (float, float)>& dev)
{
    if (s.controls.empty())
        return;
    const auto ndc = [W, H] (juce::Point<float> d) { return juce::Point<float> (d.x / static_cast<float> (W) * 2.0f - 1.0f, 1.0f - d.y / static_cast<float> (H) * 2.0f); };
    const auto clipOf = [&] (const ControlLight& c) {
        if (c.clip.isEmpty())
            return std::array<float, 4> { 0.0f, 0.0f, -1.0f, 0.0f };
        const auto a = dev (c.clip.getX(), c.clip.getBottom()), b = dev (c.clip.getRight(), c.clip.getY());
        return std::array<float, 4> { a.x, static_cast<float> (H) - a.y, b.x, static_cast<float> (H) - b.y };
    };
    const float sigma = GlintBand::sigmaPx;
    const auto glintAt = [&] (float x, float y) {
        const float d = x - (s.bandX + y * GlintBand::slope);
        return std::exp (-d * d / (2.0f * sigma * sigma));
    };
    // The bodies: a quad each (design px round its centre), 21 floats a vertex.
    auto& v = gpu->vertices;
    v.clear();
    const auto body = [&] (float cx, float cy, float hx, float hy, float kind, float a, float b, const ControlLight& c, float extra) {
        const auto clip = clipOf (c);
        const float glint = s.glint * glintAt (cx, cy);
        const float corners[6][2] { { -hx, -hy }, { hx, -hy }, { hx, hy }, { -hx, -hy }, { hx, hy }, { -hx, hy } };
        for (const auto& q : corners)
        {
            const auto n = ndc (dev (cx + q[0], cy + q[1]));
            v.insert (v.end(), { n.x, n.y, q[0], q[1], kind, a, b, c.value, c.from, c.hot, c.dim, c.alpha, c.colour.r, c.colour.g, c.colour.b, extra,
                                 clip[0], clip[1], clip[2], clip[3], glint });
        }
    };
    std::vector<ControlBead> beads;
    std::vector<float> points;
    for (const auto& c : s.controls)
    {
        if (c.alpha <= 0.002f)
            continue;
        using K = ControlLight::Kind;
        const float kind = c.kind == K::hero ? 1.0f : c.kind == K::tune ? 2.0f : 0.0f;
        switch (c.kind)
        {
            case K::knob:
            case K::hero:
            case K::tune:
            {
                const float reach = c.size + 19.0f;  // (the shadow: R + 7 round (2, 5))
                body (c.x, c.y, reach, reach, kind, c.size, 0.0f, c, c.kind == K::hero ? c.value : c.extra);
                break;
            }
            case K::pill:
                body (c.x + c.size * 0.5f, c.y + c.height * 0.5f, c.size * 0.5f + 5.0f, c.height * 0.5f + 5.0f, 3.0f, c.size * 0.5f, c.height * 0.5f, c, 0.0f);
                break;
            case K::lamp:
                body (c.x, c.y, c.size, c.size, 4.0f, c.size, std::round (c.value), c, c.extra);  // (value: 0 lit, 1 silent, 2 soloed)
                break;
            case K::line:
                if (c.thumb)
                    body (c.x + c.size * std::clamp (c.value, 0.0f, 1.0f), c.y, 3.0f, 8.0f, 5.0f, 0.0f, 0.0f, c, 0.0f);
                break;
        }
        if (c.kind == K::pill || c.kind == K::lamp || ! c.beads)
            continue;
        beads.clear();
        controlBeads (c, beads);
        const auto clip = clipOf (c);
        for (const auto& b : beads)
        {
            const auto n = ndc (dev (b.x, b.y));
            points.insert (points.end(), { n.x, n.y, b.x, b.y, b.lit ? 1.0f : 0.0f, b.factor, c.hot, c.dim, c.colour.r, c.colour.g, c.colour.b, c.alpha,
                                           clip[0], clip[1], clip[2], clip[3] });
        }
    }
    glEnable (GL_BLEND);
    const auto attributes = [] (std::initializer_list<int> sizes) {
        int total = 0;
        for (int n : sizes)
            total += n;
        GLuint index = 0;
        std::size_t offset = 0;
        for (int n : sizes)
        {
            glEnableVertexAttribArray (index);
            glVertexAttribPointer (index, n, GL_FLOAT, GL_FALSE, static_cast<GLsizei> (total * sizeof (float)), reinterpret_cast<const void*> (offset * sizeof (float)));
            offset += static_cast<std::size_t> (n);
            ++index;
        }
        return index;
    };
    if (! v.empty())
    {
        glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // (premultiplied: the bodies cover, their light adds)
        gpu->controls->use();
        glUniform1f (glGetUniformLocation (gpu->controls->getProgramID(), "k"), k);
        glUniform1f (glGetUniformLocation (gpu->controls->getProgramID(), "ink"), s.ink ? 1.0f : 0.0f);
        glBindBuffer (GL_ARRAY_BUFFER, gpu->dynamicVbo);
        glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (v.size() * sizeof (float)), v.data(), GL_STREAM_DRAW);
        const GLuint used = attributes ({ 2, 2, 4, 4, 4, 4, 1 });
        glDrawArrays (GL_TRIANGLES, 0, static_cast<GLsizei> (v.size() / 21));
        for (GLuint a = 0; a < used; ++a)
            glDisableVertexAttribArray (a);
        v.clear();
    }
    if (! points.empty())
    {
        glBlendFunc (GL_ONE, s.ink ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
        glEnable (GL_PROGRAM_POINT_SIZE);
        gpu->controlBeads->use();
        const GLuint id = gpu->controlBeads->getProgramID();
        glUniform1f (glGetUniformLocation (id, "ink"), s.ink ? 1.0f : 0.0f);
        glUniform1f (glGetUniformLocation (id, "inkBeads"), s.ink ? 1.0f : 0.0f);
        glUniform1f (glGetUniformLocation (id, "bandX"), s.bandX);
        glUniform1f (glGetUniformLocation (id, "slope"), GlintBand::slope);
        glUniform1f (glGetUniformLocation (id, "sigma"), GlintBand::sigmaPx);
        glUniform1f (glGetUniformLocation (id, "amp"), 0.5f + s.contrast * 2.2f);
        glUniform1f (glGetUniformLocation (id, "glintOn"), std::clamp (s.glint, 0.0f, 1.0f));
        glUniform1f (glGetUniformLocation (id, "pointSize"), std::max (1.0f, 1.2f * k));
        glBindBuffer (GL_ARRAY_BUFFER, gpu->dynamicVbo);
        glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (points.size() * sizeof (float)), points.data(), GL_STREAM_DRAW);
        const GLuint used = attributes ({ 2, 2, 4, 4, 4 });
        glDrawArrays (GL_POINTS, 0, static_cast<GLsizei> (points.size() / 16));
        for (GLuint a = 0; a < used; ++a)
            glDisableVertexAttribArray (a);
        glDisable (GL_PROGRAM_POINT_SIZE);
    }
}

void ResinRenderer::setInterval() noexcept
{
    if (context != nullptr)
        context->setSwapInterval (paceEvery);
}

void ResinRenderer::renderOpenGL()
{
    if (! logFrames)
    {
        drawFrame();
        return;
    }
    glFrames.begin();
    drawFrame();
    GLint viewport[4] {};
    glGetIntegerv (GL_VIEWPORT, viewport);
    glFrames.end (juce::MessageManager::getInstance()->currentThreadHasLockedMessageManager(), viewport[2], viewport[3], pictureQuality());
}

void ResinRenderer::drawFrame()
{
    if (failure.load() || gpu == nullptr)
    {
        glClearColor (0.08f, 0.08f, 0.1f, 1.0f);
        glClear (GL_COLOR_BUFFER_BIT);
        return;
    }
    {
        const std::lock_guard<std::mutex> lock (sceneLock);
        if (fresh)
        {
            drawing = pending;
            fresh = false;
        }
    }
    const double frameNow = juce::Time::getMillisecondCounterHiRes() * 0.001;
    // At least 60 frames a second, not many more: on a fast display (120, 144, 240 Hz) a frame
    // every few refreshes (144: 72 a second). The refresh rate from the median interval over
    // frames 30 .. 90: the first frames are slow to come, and a mean over them came out under
    // 90 a second on a 150 Hz display, which then drew all 150 (2026-11-06).
    // Then checked: a driver that slows down more than asked (under 50 a second) goes back to a
    // frame every refresh.
    if (paceStage < 2)
    {
        if (++paceFrames > 30)
            paceIntervals.push_back (frameNow - paceLast);
        paceLast = frameNow;
        if (paceIntervals.size() >= 60)
        {
            std::nth_element (paceIntervals.begin(), paceIntervals.begin() + 30, paceIntervals.end());
            const double median = std::max (1.0e-4, paceIntervals[30]);
            if (paceStage == 0)
            {
                // (under 2 ms a frame: the swaps are not waiting for the display; left as they are)
                refreshSec = median < 0.002 ? 1.0 / 60.0 : median;
                paceEvery = median < 0.002 ? 1 : std::clamp (static_cast<int> (std::floor (1.0 / median / 60.0 + 0.05)), 1, 8);
                paceStage = paceEvery > 1 ? 1 : 2;
                setInterval();
            }
            else
            {
                if (1.0 / median < 50.0)
                {
                    paceEvery = 1;
                    setInterval();
                }
                paceStage = 2;
            }
            paceFrames = 0;
            paceIntervals.clear();
        }
    }
    // The quality: as the governor has it (a change of resolution makes the targets again).
    const int quality = governor.level();
    if (quality != appliedQuality)
    {
        if (appliedQuality >= 0)
            gpu->viewportW = -1;  // (the targets at the new resolution)
        appliedQuality = quality;
        shownQuality.store (quality, std::memory_order_relaxed);
    }
    const bool stars = drawing.stars && quality < 1, bloom = drawing.bloom && quality < 2, deepBlur = drawing.deepBlur && quality < 2;
    if (live != nullptr)
        live->fill (drawing, frameNow);  // (the moving part at this frame's time)
    const Scene& s = drawing;
    GLint viewport[4] {};
    glGetIntegerv (GL_VIEWPORT, viewport);
    const int W = viewport[2], H = viewport[3];
    if (W <= 0 || H <= 0)
        return;
    GLint screenFbo = 0;
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screenFbo);
    glDisable (GL_SCISSOR_TEST);  // (before any clear: a host may leave it on)
    const auto rs = static_cast<float> (context->getRenderingScale());
    const float k = s.contentScale * rs;  // device px per design px
    // Design px (content) -> device px from the top left.
    const auto dev = [&] (float x, float y) {
        return juce::Point<float> ((x * s.contentScale + s.contentOffset.x) * rs, (y * s.contentScale + s.contentOffset.y) * rs);
    };
    const auto ndcX = [W] (float x) { return x / static_cast<float> (W) * 2.0f - 1.0f; };
    const auto ndcY = [H] (float y) { return 1.0f - y / static_cast<float> (H) * 2.0f; };

    // Targets for this viewport.
    const auto makeTarget = [this] (Gpu::Target& t, int w, int h, int count) {
        if (t.fbo != 0 && t.w == w && t.h == h)
            return true;
        deleteTarget (this, t.fbo, t.tex, t.count);
        t.w = w;
        t.h = h;
        t.count = count;
        glGenFramebuffers (1, &t.fbo);
        glBindFramebuffer (GL_FRAMEBUFFER, t.fbo);
        glGenTextures (count, t.tex);
        for (int i = 0; i < count; ++i)
        {
            glBindTexture (GL_TEXTURE_2D, t.tex[i]);
            glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D (GL_FRAMEBUFFER, static_cast<GLenum> (GL_COLOR_ATTACHMENT0 + i), GL_TEXTURE_2D, t.tex[i], 0);
        }
        const bool complete = glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (! complete)
            fail ("a float frame buffer is not supported");
        return complete;
    };
    if (gpu->viewportW != W || gpu->viewportH != H || gpu->lightTarget.fbo == 0)
    {
        const int lightDown = quality >= 3 ? 8 : quality >= 2 ? 4 : 2, moteDown = quality >= 3 ? 4 : quality >= 1 ? 2 : 1;
        bool ok = makeTarget (gpu->lightTarget, std::max (1, W / lightDown), std::max (1, H / lightDown), 2);
        int w = std::max (1, W / lightDown), h = std::max (1, H / lightDown);
        const int down[3] { 2, 4, 8 };
        for (int i = 0; i < 3; ++i)
        {
            ok = ok && makeTarget (gpu->level[static_cast<std::size_t> (i)], std::max (1, w / down[i]), std::max (1, h / down[i]), 1)
                 && makeTarget (gpu->temp[static_cast<std::size_t> (i)], std::max (1, w / down[i]), std::max (1, h / down[i]), 1);
        }
        ok = ok && makeTarget (gpu->moteTarget, std::max (1, W / moteDown), std::max (1, H / moteDown), 1);
        if (ok)
        {
            glBindFramebuffer (GL_FRAMEBUFFER, gpu->moteTarget.fbo);
            glClearColor (0.0f, 0.0f, 0.0f, 0.0f);
            glClear (GL_COLOR_BUFFER_BIT);
        }
        gpu->viewportW = W;
        gpu->viewportH = H;
        if (! ok)
        {
            glBindFramebuffer (GL_FRAMEBUFFER, static_cast<GLuint> (screenFbo));
            return;
        }
    }
    glBindVertexArray (gpu->vao);
    const bool timing = gpuTiming && queriesIssued - queryAt < static_cast<int> (timeQueries.size());  // (a free query)
    if (timing)
        glBeginQuery (GL_TIME_ELAPSED, timeQueries[static_cast<std::size_t> (queriesIssued % static_cast<int> (timeQueries.size()))]);
    glDisable (GL_DEPTH_TEST);
    glDisable (GL_SCISSOR_TEST);

    // ---- Each window's samples' uploads (beads, spectrum) when they changed.
    for (int wi = 0; wi < s.windows * Scene::maxPieces; ++wi)
    {
        const auto& w = s.window[static_cast<std::size_t> (wi / Scene::maxPieces)].pieces[static_cast<std::size_t> (wi % Scene::maxPieces)];
        auto& g = gpu->windows[static_cast<std::size_t> (wi)];
        if (w.beads != g.beadsKey)
        {
            g.beadsKey = w.beads;
            if (g.beadVbo == 0)
                glGenBuffers (1, &g.beadVbo);
            glBindBuffer (GL_ARRAY_BUFFER, g.beadVbo);
            std::vector<float> data;
            if (w.beads != nullptr)
            {
                data.reserve (w.beads->size() * 7);
                for (const Bead& b : *w.beads)
                    data.insert (data.end(), { b.x, b.y, b.strand, b.keyLine, b.factor, b.phase, b.light });
            }
            glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (data.size() * sizeof (float)), data.empty() ? nullptr : data.data(), GL_STATIC_DRAW);
            g.beadCount = static_cast<GLsizei> (data.size() / 7);
        }
        if (w.overview != g.overviewKey)
        {
            g.overviewKey = w.overview;
            using O = GssAudioProcessor::Overview;
            if (g.spectrum == 0)
                glGenTextures (1, &g.spectrum);
            glBindTexture (GL_TEXTURE_2D, g.spectrum);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
            if (w.overview != nullptr && w.overview->spectrum.size() == static_cast<std::size_t> (O::noteRows) * O::columns)
                glTexImage2D (GL_TEXTURE_2D, 0, GL_R32F, O::columns, O::noteRows, 0, GL_RED, GL_FLOAT, w.overview->spectrum.data());
            else
            {
                const float zero = 0.0f;
                glTexImage2D (GL_TEXTURE_2D, 0, GL_R32F, 1, 1, 0, GL_RED, GL_FLOAT, &zero);
            }
        }
    }

    // The strips' waveforms (2026-11-21): each sample's least and most a column, when it changed.
    for (int wi = 0; wi < 2 * gss::maxPieces; ++wi)
    {
        const auto& strip = s.strips[static_cast<std::size_t> (wi / gss::maxPieces)];
        const int n = wi % gss::maxPieces;
        const auto& overview = n < strip.numWaves && ! strip.area.isEmpty() ? strip.waves[static_cast<std::size_t> (n)].overview : nullptr;
        auto& g = gpu->waves[static_cast<std::size_t> (wi)];
        if (overview == g.key)
            continue;
        g.key = overview;
        if (overview == nullptr)
            continue;  // (its texture kept for the next one)
        const auto columns = std::min (overview->waveMin.size(), overview->waveMax.size());
        std::vector<float> data;
        data.reserve (2 * std::max<std::size_t> (1, columns));
        float peak = 1.0e-3f;
        for (std::size_t c = 0; c < columns; ++c)
        {
            const float lo = overview->waveMin[c], hi = overview->waveMax[c];
            data.push_back (std::isfinite (lo) ? lo : 0.0f);
            data.push_back (std::isfinite (hi) ? hi : 0.0f);
            peak = std::max ({ peak, std::abs (data[data.size() - 2]), std::abs (data.back()) });
        }
        if (data.empty())
            data = { 0.0f, 0.0f };
        g.gain = 1.0f / peak;
        if (g.tex == 0)
            glGenTextures (1, &g.tex);
        glBindTexture (GL_TEXTURE_2D, g.tex);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D (GL_TEXTURE_2D, 0, GL_RG32F, static_cast<GLsizei> (data.size() / 2), 1, 0, GL_RG, GL_FLOAT, data.data());
    }

    // The light quads' vertices: x0, y0, x1, y1 in design px (content), the profile's local
    // range, colour, weights.
    auto& v = gpu->vertices;
    const auto quad = [&] (float x0, float y0, float x1, float y1, float lx, float ly, const Rgb& c, float level, float glowW, float beamW, float grainW,
                           float mode) {
        const auto a = dev (x0, y0), b = dev (x1, y1);
        const float corners[6][4] { { a.x, a.y, -lx, -ly }, { b.x, a.y, lx, -ly }, { b.x, b.y, lx, ly },
                                    { a.x, a.y, -lx, -ly }, { b.x, b.y, lx, ly }, { a.x, b.y, -lx, ly } };
        for (const auto& q : corners)
            v.insert (v.end(), { ndcX (q[0]), ndcY (q[1]), q[2], q[3], c.r, c.g, c.b, level, glowW, beamW, grainW, mode });
    };
    float quadsInk = 0.0f;  // (the light's own buffers: light; the last ones, on the screen: as the look has them)
    const auto drawQuads = [&] {
        if (v.empty())
            return;
        gpu->light->use();
        glUniform1f (glGetUniformLocation (gpu->light->getProgramID(), "ink"), quadsInk);
        glBindBuffer (GL_ARRAY_BUFFER, gpu->dynamicVbo);
        glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (v.size() * sizeof (float)), v.data(), GL_STREAM_DRAW);
        const GLsizei stride = 12 * sizeof (float);
        const int sizes[4] { 2, 2, 4, 4 };
        std::size_t offset = 0;
        for (GLuint a = 0; a < 4; ++a)
        {
            glEnableVertexAttribArray (a);
            glVertexAttribPointer (a, sizes[a], GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*> (offset * sizeof (float)));
            offset += static_cast<std::size_t> (sizes[a]);
        }
        glDrawArrays (GL_TRIANGLES, 0, static_cast<GLsizei> (v.size() / 12));
        for (GLuint a = 0; a < 4; ++a)
            glDisableVertexAttribArray (a);
        v.clear();
    };
    // (the room) A vertex at a design point; a thin quad from a to b, `half` design px either side
    // (local x across, y -1 at a .. 1 at b).
    const auto vert = [&] (juce::Point<float> p, float lx, float ly, const Rgb& c, float level, float glowW, float beamW, float grainW, float mode) {
        const auto q = dev (p.x, p.y);
        v.insert (v.end(), { ndcX (q.x), ndcY (q.y), lx, ly, c.r, c.g, c.b, level, glowW, beamW, grainW, mode });
    };
    const auto segment = [&] (juce::Point<float> a, juce::Point<float> b, float half, const Rgb& c, float level, float glowW, float beamW, float grainW, float mode) {
        const float len = a.getDistanceFrom (b);
        if (len < 0.01f || level <= 0.0f)
            return;
        const juce::Point<float> n { -(b.y - a.y) / len * half, (b.x - a.x) / len * half };
        vert (a - n, -1.0f, -1.0f, c, level, glowW, beamW, grainW, mode);
        vert (a + n, 1.0f, -1.0f, c, level, glowW, beamW, grainW, mode);
        vert (b + n, 1.0f, 1.0f, c, level, glowW, beamW, grainW, mode);
        vert (a - n, -1.0f, -1.0f, c, level, glowW, beamW, grainW, mode);
        vert (b + n, 1.0f, 1.0f, c, level, glowW, beamW, grainW, mode);
        vert (b - n, -1.0f, 1.0f, c, level, glowW, beamW, grainW, mode);
    };
    // (the light look, 2026-11-14: the room hands its colours over as the theme has them, ink; taken for
    // light they were nearly none, and the room's objects were not seen. Here each is light again, of the
    // hue its ink has once laid: lit() cubes the hue)
    const auto rgbOf = [inkNow = s.ink] (const RoomLight::Colour3& c) {
        if (! inkNow)
            return Rgb { c.r, c.g, c.b };
        const float most = std::max ({ c.r, c.g, c.b, 1.0e-4f });
        // (the layers' own colours come as light, the model's, bright: as they are. The theme's roles come as
        // ink, dark: the darker the ink, the more of it; a pale role, ash against text, stays the fainter mark)
        if (most >= 0.75f)
            return Rgb { c.r, c.g, c.b };
        const float much = std::clamp ((0.75f - most) / 0.6f, 0.2f, 1.0f);
        return Rgb { much * std::cbrt (std::max (0.0f, c.r) / most), much * std::cbrt (std::max (0.0f, c.g) / most), much * std::cbrt (std::max (0.0f, c.b) / most) };
    };
    // A textured quad over design rect r (uv u0..u1 across, 0..1 up), or the whole target.
    const auto texturedQuad = [&] (juce::Rectangle<float> r, bool whole, float u0 = 0.0f, float u1 = 1.0f) {
        float x0 = -1.0f, y0 = -1.0f, x1 = 1.0f, y1 = 1.0f;
        if (! whole)
        {
            const auto a = dev (r.getX(), r.getBottom()), b = dev (r.getRight(), r.getY());
            x0 = ndcX (a.x);
            y0 = ndcY (a.y);
            x1 = ndcX (b.x);
            y1 = ndcY (b.y);
        }
        const float q[24] { x0, y0, u0, 0.0f, x1, y0, u1, 0.0f, x1, y1, u1, 1.0f, x0, y0, u0, 0.0f, x1, y1, u1, 1.0f, x0, y1, u0, 1.0f };
        glBindBuffer (GL_ARRAY_BUFFER, gpu->dynamicVbo);
        glBufferData (GL_ARRAY_BUFFER, sizeof (q), q, GL_STREAM_DRAW);
        glEnableVertexAttribArray (0);
        glEnableVertexAttribArray (1);
        glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof (float), nullptr);
        glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof (float), reinterpret_cast<const void*> (2 * sizeof (float)));
        glDrawArrays (GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray (0);
        glDisableVertexAttribArray (1);
    };
    const GLenum first = GL_COLOR_ATTACHMENT0;
    // What is drawn next only within the room's slab (window[1]'s), in a target w x h px.
    const auto roomOnly = [&] (int w, int h) {
        const auto& slab = s.window[1].slab;
        const auto tl = dev (slab.getX(), slab.getY()), br = dev (slab.getRight(), slab.getBottom());
        const float sx = static_cast<float> (w) / static_cast<float> (W), sy = static_cast<float> (h) / static_cast<float> (H);
        glEnable (GL_SCISSOR_TEST);
        const auto x0 = static_cast<GLint> (std::floor (tl.x * sx)), y0 = static_cast<GLint> (std::floor ((static_cast<float> (H) - br.y) * sy));
        const auto x1 = static_cast<GLint> (std::ceil (br.x * sx)), y1 = static_cast<GLint> (std::ceil ((static_cast<float> (H) - tl.y) * sy));
        glScissor (x0, y0, std::max (0, x1 - x0), std::max (0, y1 - y0));
    };

    // ---- The motes (ART_DIRECTION §6): the last frames' fading (30 % gone a 60th of a second),
    // then this frame's: an ellipse each grain's size, and a core line along its longer side.
    auto& mt = gpu->moteTarget;
    {
        const double dt = lastFrame > 0.0 ? std::clamp (frameNow - lastFrame, 0.0, 0.2) : 1.0 / 60.0;
        lastFrame = frameNow;
        const auto keep = static_cast<float> (std::pow (0.7, dt * 60.0));
        // What each frame adds, as its fade takes away: the same steady light at any frame rate
        // (60 a second: 1; faster, less each frame).
        const float frameShare = (1.0f - keep) / 0.3f;
        glBindFramebuffer (GL_FRAMEBUFFER, mt.fbo);
        glDrawBuffers (1, &first);
        glViewport (0, 0, mt.w, mt.h);
        glEnable (GL_BLEND);
        glBlendFunc (GL_ZERO, GL_CONSTANT_COLOR);
        glBlendColor (keep, keep, keep, keep);
        gpu->copy->use();
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, gpu->black);
        glUniform1i (glGetUniformLocation (gpu->copy->getProgramID(), "source"), 0);
        glUniform1f (glGetUniformLocation (gpu->copy->getProgramID(), "gain"), 0.0f);
        texturedQuad ({}, true);
        glBlendFunc (GL_ONE, GL_ONE);
        for (int wi = 0; wi < s.windows; ++wi)
        {
            const auto& w = s.window[static_cast<std::size_t> (wi)];
            if (w.thin || w.hidden)
                continue;
            // The layers' rails (2026-11-07), left of the plot: a sharp line over each layer's
            // range, an unlit grey one when silent, a tungsten frame round a soloed one.
            for (int r = 0; r < std::min (w.numRails, Scene::maxRails); ++r)
            {
                const auto& rail = w.rails[static_cast<std::size_t> (r)];
                if (rail.alpha <= 0.002f)
                    continue;
                const float x = w.plot.getX() + rail.x;
                const float top = w.plot.getY() + std::clamp (rail.top, 0.0f, w.plot.getHeight());
                const float bottom = w.plot.getY() + std::clamp (rail.bottom, 0.0f, w.plot.getHeight());
                if (bottom <= top)
                    continue;
                const float half = std::max (0.45f, 0.6f / std::max (0.1f, k));  // (about a device pixel and a bit)
                if (rail.silent)
                {
                    quad (x - half, top, x + half, bottom, 1.0f, 1.0f, Rgb { 0.29f, 0.282f, 0.271f }, 0.3f * rail.alpha * frameShare, 1.0f, 0.0f, 0.0f, 3.0f);
                    continue;
                }
                const float line = (0.25f + 0.75f * railLit (w, r)) * (w.highlight >= 0 && w.highlight != r ? 0.3f : 1.0f);
                quad (x - half, top, x + half, bottom, 1.0f, 1.0f, lightAt (rail.light), line * rail.alpha * frameShare, 1.1f, 0.0f, 0.0f, 3.0f);
                if (rail.solo)
                {
                    // (a short tungsten tick over and under it: sides would run into its neighbours)
                    const Rgb tungsten { 1.0f, 216.0f / 255.0f, 183.0f / 255.0f };
                    for (const float end : { top - 4.0f, bottom + 4.0f })
                        quad (x - 3.0f, end - half, x + 3.0f, end + half, 1.0f, 1.0f, tungsten, 0.6f * rail.alpha * frameShare, 1.0f, 0.0f, 0.0f, 6.0f);
                }
            }
            // Classic's bands (2026-11-07): a sharp rung across the strip at each band's centre
            // (fainter where they crowd); one band: a single line down it.
            if (w.rungsAlpha > 0.002f && w.numRungs > 0)
            {
                const float left = w.plot.getX() - gsslayout::railWidth + 6.0f, right = w.plot.getX() - 6.0f;
                const float half = std::max (0.45f, 0.6f / std::max (0.1f, k));
                if (w.rungsWhole)
                {
                    const float lit = 0.15f + 0.85f * w.rungs[0].level;
                    const float x = 0.5f * (left + right);
                    quad (x - half, w.plot.getY(), x + half, w.plot.getBottom(), 1.0f, 1.0f, lightAt (0.5f), (0.25f + 0.75f * lit) * w.rungsAlpha * frameShare,
                          1.1f, 0.0f, 0.0f, 3.0f);
                }
                else
                {
                    const float crowd = std::clamp (w.rungGap / 6.0f, 0.35f, 1.0f);
                    for (int i = 0; i < std::min (w.numRungs, Scene::maxRungs); ++i)
                    {
                        const auto& rung = w.rungs[static_cast<std::size_t> (i)];
                        if (rung.y < 0.0f || rung.y > w.plot.getHeight())
                            continue;
                        const float lit = 0.15f + 0.85f * rung.level;
                        const float y = w.plot.getY() + rung.y;
                        quad (left, y - half, right, y + half, 1.0f, 1.0f, lightAt (rung.light), (0.25f + 0.75f * lit) * crowd * w.rungsAlpha * frameShare, 1.1f,
                              0.0f, 0.0f, 6.0f);
                    }
                }
            }
            for (const auto& f : w.footprints)
            {
                if (f.attack)
                    continue;
                const Rgb c = lightAt (f.light);
                const float cx = w.plot.getX() + f.cx, cy = w.plot.getY() + f.cy;
                const float rx = std::max (1.2f, f.hw), ry = std::max (1.2f, f.hh);
                // (a grain's power can pass 1: a mote is at most fully lit; dimmer as the sound is quieter)
                const float level = std::min (1.0f, f.level) * f.strength * frameShare * (0.2f + 0.8f * w.soundLight) * w.moteScale;
                quad (cx - rx, cy - ry, cx + rx, cy + ry, 1.0f, 1.0f, c, level, moteGlow, 0.0f, 0.0f, 4.0f);
                const float half = std::max (0.3f, 0.5f / std::max (0.1f, k));  // (at least a device pixel thick)
                if (rx >= ry)
                    quad (cx - 0.56f * rx, cy - half, cx + 0.56f * rx, cy + half, 1.0f, 1.0f, c, level, moteLine, 0.0f, 0.0f, 6.0f);
                else
                    quad (cx - half, cy - 0.56f * ry, cx + half, cy + 0.56f * ry, 1.0f, 1.0f, c, level, moteLine, 0.0f, 0.0f, 3.0f);
            }
        }
        // (2026-11-21) The tracks' strips, sharp: each grain a small light and a bright dot in it, a
        // tile a dash, where each reads at this frame's time. (The playheads' lines are drawn last, on
        // the screen: here their afterglow stood beside them as they moved, a line or two too many.)
        for (const auto& strip : s.strips)
        {
            if (strip.area.isEmpty() || strip.alpha <= 0.002f)
                continue;
            const float half = std::max (0.5f, 0.65f / std::max (0.1f, k));
            // (each one's share as they crowd, as the windows' motes: many are a haze, not a white bar)
            const float crowd = 1.0f / std::max (1.0f, std::sqrt (static_cast<float> (strip.grains.size()) / 60.0f));
            for (const auto& g : strip.grains)
            {
                const double age = s.time - g.stamp;
                const float level = stripGrainLevel (age, g.life, g.gain) * strip.alpha * frameShare * crowd * (g.tile ? 0.22f : 1.0f);
                if (! (level > 0.0f))
                    continue;
                const float x = g.x + g.dx * static_cast<float> (std::clamp (age / std::max (1.0e-3, static_cast<double> (g.length)), 0.0, 1.0));
                const Rgb c = lightAt (g.light);
                const float pad = 2.6f * std::max (1.0f, g.halfHeight);
                quad (x - g.halfWidth - pad, g.y - g.halfHeight - pad, x + g.halfWidth + pad, g.y + g.halfHeight + pad, 1.0f, 1.0f, c, level, stripGrainGlow, 0.0f, 0.0f, 4.0f);
                if (g.tile)
                    quad (x - g.halfWidth, g.y - std::max (g.halfHeight, half), x + g.halfWidth, g.y + std::max (g.halfHeight, half), 1.0f, 1.0f, c, level, stripGrainCore, 0.0f,
                          0.0f, 6.0f);
                else
                {
                    const float r = std::max (g.halfWidth, 1.6f * half) * 1.6f;  // (the mote's shape: its bright middle the dot's size)
                    quad (x - r, g.y - r, x + r, g.y + r, 1.0f, 1.0f, c, level, stripGrainCore, 0.0f, 0.0f, 4.0f);
                }
            }
        }
        // (2026-11-10) The room's sharp light: each cone's rays and its two sides; its motes.
        // (Kept to its slab, 2026-11-21: a cone's rays start above it, where nothing showed them
        // until the tracks' strips, which show what is in this buffer where they are.)
        if (s.room.look > 0)
        {
            drawQuads();
            roomOnly (mt.w, mt.h);
            const float line = std::max (0.4f, 0.55f / std::max (0.1f, k));
            for (const auto& cone : s.room.cones)
            {
                const Rgb c = rgbOf (cone.colour);
                const float lv = cone.level * frameShare * (cone.sharp ? 1.5f : 1.0f);
                for (int i = 0; i < RoomLight::footPoints; i += 2)
                    segment (cone.apex, cone.foot[static_cast<std::size_t> (i)], line, c, 0.06f * lv, moteLine, 0.0f, 0.0f, 7.0f);
                segment (cone.apex, cone.sideA, line * 1.2f, c, 0.32f * lv, moteLine, 0.0f, 0.0f, 7.0f);
                segment (cone.apex, cone.sideB, line * 1.2f, c, 0.32f * lv, moteLine, 0.0f, 0.0f, 7.0f);
            }
            for (const auto& m : s.room.motes)
            {
                const Rgb c = rgbOf (m.colour);
                const float lv = std::min (1.0f, m.level) * frameShare;
                const float r = std::max (1.0f, m.r), core = std::max (0.8f, 1.1f - 0.4f * m.depth);
                quad (m.x - r, m.y - r, m.x + r, m.y + r, 1.0f, 1.0f, c, lv * 0.6f * (1.0f - 0.3f * m.depth), moteGlow, 0.0f, 0.0f, 4.0f);
                quad (m.x - core, m.y - core, m.x + core, m.y + core, 1.0f, 1.0f, c, lv * (1.0f - 0.62f * m.depth), moteLine * 2.0f, 0.0f, 0.0f, 4.0f);
            }
            // (step 2) What lies on the light: the paths' and afterglow's beads, the handles, the
            // objects' beads and lines; each bead a small glowing point, each line a thin one
            // (its colour and strength from one end to the other, in four steps).
            for (const auto& dot : s.room.dots)
            {
                const float r = std::max (0.75f, 0.6f * dot.size);
                quad (dot.x - r, dot.y - r, dot.x + r, dot.y + r, 1.0f, 1.0f, rgbOf (dot.colour), std::min (1.0f, dot.alpha) * frameShare, 0.8f, 0.0f, 0.0f, 4.0f);
            }
            for (const auto& ln : s.room.lines)
            {
                if (ln.soft)
                    continue;
                const float half = std::max (line, 0.5f * ln.width);
                constexpr int steps = 4;
                for (int i = 0; i < steps; ++i)
                {
                    const float u0 = static_cast<float> (i) / steps, u1 = static_cast<float> (i + 1) / steps, um = 0.5f * (u0 + u1);
                    const Rgb ca = rgbOf (ln.colourA), cb = rgbOf (ln.colourB);
                    const Rgb c { ca.r + (cb.r - ca.r) * um, ca.g + (cb.g - ca.g) * um, ca.b + (cb.b - ca.b) * um };
                    const float level = std::min (1.0f, ln.alphaA + (ln.alphaB - ln.alphaA) * um) * frameShare;
                    segment (ln.a + (ln.b - ln.a) * u0, ln.a + (ln.b - ln.a) * u1, half, c, level, 0.4f, 0.0f, 0.0f, 1.0f);
                }
            }
        }
        drawQuads();
        glDisable (GL_SCISSOR_TEST);
    }

    // ---- The light (glow + field), half the viewport.
    auto& lt = gpu->lightTarget;
    glBindFramebuffer (GL_FRAMEBUFFER, lt.fbo);
    const GLenum both[2] { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    glDrawBuffers (2, both);
    glViewport (0, 0, lt.w, lt.h);
    glClearColor (0.0f, 0.0f, 0.0f, 0.0f);
    glClear (GL_COLOR_BUFFER_BIT);
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, GL_ONE);
    constexpr float inten = 2.1f;  // the sample's beams in the resin
    for (int wi = 0; wi < s.windows; ++wi)
    {
        const auto& w = s.window[static_cast<std::size_t> (wi)];
        if (w.hidden)
            continue;
        const auto& plot = w.plot;
        for (const auto& beam : w.beams)
        {
            const Rgb c = lightAt (beam.light);
            const float x = plot.getX() + beam.x;
            const float hw = beam.frozen ? 2.5f : std::max (3.0f, beam.halfWidth);
            const float top = plot.getY() + std::clamp (beam.top, 0.0f, plot.getHeight());
            const float bottom = plot.getY() + std::clamp (beam.bottom, 0.0f, plot.getHeight());
            const float glow = std::clamp (beam.glow, 0.0f, 1.0f);
            if (beam.fullHeight)
                quad (x - 2.5f * hw, plot.getY(), x + 2.5f * hw, plot.getBottom(), 2.5f, 1.0f, c, beam.level * glow, 0.06f * inten, 0.25f, 0.0f, 1.0f);
            if (bottom > top)
            {
                quad (x - 2.5f * hw, top, x + 2.5f * hw, bottom, 2.5f, 1.0f, c, beam.level * glow, 0.22f * inten, 0.75f, 0.0f, 2.0f);
                const float line = std::max (0.5f, 0.6f / std::max (0.1f, k));
                quad (x - line, top, x + line, bottom, 1.0f, 1.0f, c, beam.level * (0.3f + 0.7f * glow), beam.frozen ? 0.85f : 0.5f, 0.0f, 0.0f, 3.0f);
            }
        }
        // The layers' rails: a faint glow round each lit one (their lines are sharp, with the motes).
        for (int r = 0; r < std::min (w.numRails, Scene::maxRails) && ! w.thin; ++r)
        {
            const auto& rail = w.rails[static_cast<std::size_t> (r)];
            const float lit = railLit (w, r);
            if (rail.alpha <= 0.002f || rail.silent || lit <= 0.0f)
                continue;
            const float x = plot.getX() + rail.x;
            const float top = plot.getY() + std::clamp (rail.top, 0.0f, plot.getHeight());
            const float bottom = plot.getY() + std::clamp (rail.bottom, 0.0f, plot.getHeight());
            if (bottom > top)
                quad (x - 2.5f, top, x + 2.5f, bottom, 2.5f, 1.0f, lightAt (rail.light), lit * rail.alpha, 0.05f * inten, 0.0f, 0.0f, 2.0f);
        }
        // Classic's rungs: each one's glow, out towards its neighbours' centres (within the strip
        // and a little into the plot, as the rails').
        if (w.rungsAlpha > 0.002f && w.numRungs > 0 && ! w.thin && ! w.rungsWhole && w.rungGap > 0.0f)
        {
            const float cx = plot.getX() - 0.5f * gsslayout::railWidth;
            const float hw = 0.5f * gsslayout::railWidth - 4.0f, hh = 0.9f * w.rungGap;
            const float crowd = std::clamp (w.rungGap / 6.0f, 0.35f, 1.0f);
            for (int i = 0; i < std::min (w.numRungs, Scene::maxRungs); ++i)
            {
                const auto& rung = w.rungs[static_cast<std::size_t> (i)];
                if (rung.y < -w.rungGap || rung.y > plot.getHeight() + w.rungGap)
                    continue;
                const float lit = 0.15f + 0.85f * rung.level;
                const float y = plot.getY() + rung.y;
                quad (cx - 1.6f * hw, y - 1.6f * hh, cx + 1.6f * hw, y + 1.6f * hh, 1.6f, 1.6f, lightAt (rung.light), lit * crowd * w.rungsAlpha,
                      0.05f * inten, 0.0f, 0.0f, 0.0f);
            }
        }
        for (const auto& f : w.footprints)
        {
            const Rgb c = lightAt (f.light);
            const float cx = plot.getX() + f.cx, cy = plot.getY() + f.cy;
            if (f.attack)
                quad (cx - 2.5f * f.hw, plot.getY(), cx + 2.5f * f.hw, plot.getBottom(), 2.5f, 1.0f, c, f.level * (0.4f + 0.6f * w.soundLight), 0.5f, 0.0f, 0.6f, 1.0f);  // (a note's onset shows even after silence)
            else
                quad (cx - 1.6f * f.hw, cy - 1.6f * f.hh, cx + 1.6f * f.hw, cy + 1.6f * f.hh, 1.6f, 1.6f, c, f.level * f.strength * w.moteScale, 0.0f, 0.0f, 0.7f, 5.0f);
        }
    }
    // (2026-11-21) The tracks' strips, soft: each layer's playhead's light, as wide as its spray, in
    // its row (the grains' own comes with the motes' bloom).
    for (const auto& strip : s.strips)
    {
        if (strip.area.isEmpty() || strip.alpha <= 0.002f)
            continue;
        for (const auto& tick : strip.ticks)
        {
            const float flare = attackFlash (s.time, tick.attackAt);
            // (no taller than leaves it within its strip: with few layers a row is most of the strip's height)
            const float hw = 0.75f * tick.halfSpray, hh = std::min (std::max (5.0f, 2.0f * tick.halfHeight) * (1.0f + 0.8f * flare), 0.35f * strip.area.getHeight());
            quad (tick.x - 1.6f * hw, tick.y - 1.6f * hh, tick.x + 1.6f * hw, tick.y + 1.6f * hh, 1.6f, 1.6f, lightAt (tick.light), tick.level * (1.0f + 0.8f * flare) * strip.alpha,
                  stripBeam * inten, 0.0f, 0.0f, 0.0f);
        }
    }
    // (2026-11-10) The room's soft light: each cone's haze, body, sides and pool (the pools'
    // field lights the floor's beads). (Kept to its slab, as its sharp light.)
    if (s.room.look > 0)
    {
        drawQuads();
        roomOnly (lt.w, lt.h);
        for (const auto& cone : s.room.cones)
        {
            const Rgb c = rgbOf (cone.colour);
            const float lv = cone.level * (cone.sharp ? 1.3f : 1.0f);
            const auto ctr = cone.centre;
            const float hazeW = cone.rx * 1.9f + 30.0f, hazeH = std::min (cone.ry * 2.2f + (ctr.y - cone.apex.y) * 0.3f, 210.0f);
            quad (ctr.x - hazeW, ctr.y - cone.ry - hazeH, ctr.x + hazeW, ctr.y - cone.ry + hazeH, 1.0f, 1.0f, c, lv, 0.035f * inten, 0.0f, 0.0f, 0.0f);
            for (int i = 0; i < RoomLight::footPoints; ++i)
            {
                vert (cone.apex, 0.0f, -1.0f, c, lv, 0.04f * inten, 0.0f, 0.0f, 8.0f);
                vert (cone.foot[static_cast<std::size_t> (i)], 0.0f, 1.0f, c, lv, 0.04f * inten, 0.0f, 0.0f, 8.0f);
                vert (cone.foot[static_cast<std::size_t> ((i + 1) % RoomLight::footPoints)], 0.0f, 1.0f, c, lv, 0.04f * inten, 0.0f, 0.0f, 8.0f);
            }
            for (const auto side : { cone.sideA, cone.sideB })
                segment (cone.apex, side, 3.0f, c, lv, 0.05f * inten, 0.0f, 0.0f, 7.0f);
            quad (ctr.x - cone.rx * 1.15f, ctr.y - cone.ry * 1.15f, ctr.x + cone.rx * 1.15f, ctr.y + cone.ry * 1.15f, 1.0f, 1.0f, c, lv, 0.12f * inten, 0.0f, 0.3f, 0.0f);
        }
        // (step 2) The objects' soft light, diffused in the resin.
        for (const auto& gl : s.room.glows)
            quad (gl.centre.x - gl.rx, gl.centre.y - gl.ry, gl.centre.x + gl.rx, gl.centre.y + gl.ry, 1.0f, 1.0f, rgbOf (gl.colour), gl.level, 0.55f, 0.0f, 0.0f, 0.0f);
        for (const auto& ln : s.room.lines)
            if (ln.soft)
                segment (ln.a, ln.b, std::max (1.0f, 0.5f * ln.width), rgbOf (ln.colourA), 0.5f * (ln.alphaA + ln.alphaB), 0.55f, 0.0f, 0.0f, 1.0f);
    }
    drawQuads();
    glDisable (GL_SCISSOR_TEST);
    // The spectrum's glow (each sample's in its clip).
    gpu->strands->use();
    for (int wi = 0; wi < s.windows * Scene::maxPieces; ++wi)
    {
        const auto& win = s.window[static_cast<std::size_t> (wi / Scene::maxPieces)];
        const int pi = wi % Scene::maxPieces;
        if (pi >= win.numPieces || win.thin || win.hidden)
            continue;
        const auto& w = win.pieces[static_cast<std::size_t> (pi)];
        if (w.overview == nullptr)
            continue;
        using O = GssAudioProcessor::Overview;
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, gpu->windows[static_cast<std::size_t> (wi)].spectrum);
        const GLuint id = gpu->strands->getProgramID();
        glUniform1i (glGetUniformLocation (id, "spectrum"), 0);
        glUniform1f (glGetUniformLocation (id, "noteBottom"), noteBottom);
        glUniform1f (glGetUniformLocation (id, "noteTop"), noteTop);
        glUniform1f (glGetUniformLocation (id, "noteLow"), static_cast<float> (O::noteLow));
        glUniform1f (glGetUniformLocation (id, "rows"), static_cast<float> (O::noteRows));
        glUniform1f (glGetUniformLocation (id, "pxPerSemitone"), win.plot.getHeight() / (noteTop - noteBottom));
        glUniform1f (glGetUniformLocation (id, "intensity"), 0.11f);
        texturedQuad (w.clip.isEmpty() ? win.plot : w.clip, false, w.clipFrom, w.clipTo);
    }
    glDrawBuffers (1, &first);
    gpu->copy->use();
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, mt.tex[0]);
    glUniform1i (glGetUniformLocation (gpu->copy->getProgramID(), "source"), 0);
    glUniform1f (glGetUniformLocation (gpu->copy->getProgramID(), "gain"), moteBloom);
    texturedQuad ({}, true);
    glDisable (GL_BLEND);

    // ---- The diffusion: downsample and blur, three levels.
    const auto pass = [&] (Gpu::Target& to, GLuint source, juce::OpenGLShaderProgram& program, float sx, float sy, float sigma) {
        glBindFramebuffer (GL_FRAMEBUFFER, to.fbo);
        glDrawBuffers (1, &first);
        glViewport (0, 0, to.w, to.h);
        program.use();
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, source);
        const GLuint id = program.getProgramID();
        glUniform1i (glGetUniformLocation (id, "source"), 0);
        if (&program == gpu->copy.get())
            glUniform1f (glGetUniformLocation (id, "gain"), 1.0f);
        if (&program == gpu->blur.get())
        {
            glUniform2f (glGetUniformLocation (id, "step"), sx, sy);
            glUniform1f (glGetUniformLocation (id, "sigma"), sigma);
        }
        texturedQuad ({}, true);
    };
    const float designSigma[3] { 2.5f, 10.0f, 28.0f };
    GLuint source = lt.tex[0];
    int sourceW = lt.w;
    for (int i = 0; i < 3; ++i)
    {
        auto& lv = gpu->level[static_cast<std::size_t> (i)];
        auto& tm = gpu->temp[static_cast<std::size_t> (i)];
        pass (lv, source, *gpu->copy, 0.0f, 0.0f, 0.0f);
        const float texelDesign = static_cast<float> (W) / static_cast<float> (lv.w) / std::max (0.1f, k);  // design px per texel
        const float sigma = std::clamp (designSigma[i] / texelDesign, 0.5f, 3.0f);
        pass (tm, lv.tex[0], *gpu->blur, 1.0f / static_cast<float> (lv.w), 0.0f, sigma);
        pass (lv, tm.tex[0], *gpu->blur, 0.0f, 1.0f / static_cast<float> (lv.h), sigma);
        source = lv.tex[0];
        sourceW = lv.w;
    }
    juce::ignoreUnused (sourceW);

    // ---- To the screen: the slabs, then the beads.
    glBindFramebuffer (GL_FRAMEBUFFER, static_cast<GLuint> (screenFbo));
    glViewport (0, 0, W, H);
    glClearColor (s.background.getFloatRed(), s.background.getFloatGreen(), s.background.getFloatBlue(), 1.0f);
    glClear (GL_COLOR_BUFFER_BIT);
    for (int wi = 0; wi < s.windows; ++wi)
    {
        const auto& w = s.window[static_cast<std::size_t> (wi)];
        if (w.hidden)
            continue;
        gpu->slab->use();
        const GLuint id = gpu->slab->getProgramID();
        const GLuint textures[4] { lt.tex[0], gpu->level[0].tex[0], gpu->level[1].tex[0], gpu->level[2].tex[0] };
        const char* names[4] { "glow", "blur1", "blur2", "blur3" };
        for (int t = 0; t < 4; ++t)
        {
            glActiveTexture (static_cast<GLenum> (GL_TEXTURE0 + t));
            glBindTexture (GL_TEXTURE_2D, textures[t]);
            glUniform1i (glGetUniformLocation (id, names[t]), t);
        }
        const auto tl = dev (w.slab.getX(), w.slab.getY()), br = dev (w.slab.getRight(), w.slab.getBottom());
        glUniform2f (glGetUniformLocation (id, "viewport"), static_cast<float> (W), static_cast<float> (H));
        glUniform4f (glGetUniformLocation (id, "slab"), tl.x, static_cast<float> (H) - br.y, br.x, static_cast<float> (H) - tl.y);
        glUniform1f (glGetUniformLocation (id, "radius"), 12.0f * k);
        glUniform1f (glGetUniformLocation (id, "k"), k);
        glUniform1f (glGetUniformLocation (id, "bandTopX"), tl.x + w.glintX * (br.x - tl.x));
        glUniform1f (glGetUniformLocation (id, "slope"), GlintBand::slope);
        glUniform1f (glGetUniformLocation (id, "sheenR"), 180.0f * k);
        glUniform1f (glGetUniformLocation (id, "glintOn"), std::clamp (s.glint, 0.0f, 1.0f));
        glUniform4f (glGetUniformLocation (id, "weights"), 0.35f, 0.7f, 0.7f, deepBlur ? 0.5f : 0.0f);
        const auto bg = s.background;
        glUniform3f (glGetUniformLocation (id, "background"), bg.getFloatRed(), bg.getFloatGreen(), bg.getFloatBlue());
        glUniform1f (glGetUniformLocation (id, "dim"), w.dim);
        glUniform1f (glGetUniformLocation (id, "bare"), w.bare ? 1.0f : 0.0f);
        glUniform1f (glGetUniformLocation (id, "ink"), s.ink ? 1.0f : 0.0f);
        setLook (id, w.look);
        texturedQuad (w.slab.expanded (static_cast<float> (slabMargin)), false);
    }
    // ---- The tracks' strips (2026-11-21): each one's well with the diffused light in it, then each
    // clip's waveform (dimmer while a note sounds, lit where the light falls on it).
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // (premultiplied)
    for (std::size_t si = 0; si < s.strips.size(); ++si)
    {
        const auto& strip = s.strips[si];
        if (strip.area.isEmpty() || strip.alpha <= 0.002f)
            continue;
        const auto lightTextures = [&] (GLuint id, int count) {
            const GLuint textures[3] { lt.tex[0], gpu->level[0].tex[0], gpu->level[1].tex[0] };
            const char* names[3] { "glow", "blur1", "blur2" };
            for (int t = 0; t < count; ++t)
            {
                glActiveTexture (static_cast<GLenum> (GL_TEXTURE1 + t));
                glBindTexture (GL_TEXTURE_2D, textures[t]);
                glUniform1i (glGetUniformLocation (id, names[t]), 1 + t);
            }
            glUniform2f (glGetUniformLocation (id, "viewport"), static_cast<float> (W), static_cast<float> (H));
            glUniform1f (glGetUniformLocation (id, "ink"), s.ink ? 1.0f : 0.0f);
        };
        {
            gpu->well->use();
            const GLuint id = gpu->well->getProgramID();
            lightTextures (id, 3);
            const auto tl = dev (strip.area.getX(), strip.area.getY()), br = dev (strip.area.getRight(), strip.area.getBottom());
            glUniform4f (glGetUniformLocation (id, "rect"), tl.x, static_cast<float> (H) - br.y, br.x, static_cast<float> (H) - tl.y);
            glUniform1f (glGetUniformLocation (id, "radius"), 9.0f * k);
            glUniform1f (glGetUniformLocation (id, "k"), k);
            glUniform1f (glGetUniformLocation (id, "alpha"), std::clamp (strip.alpha, 0.0f, 1.0f));
            glUniform3f (glGetUniformLocation (id, "hi"), strip.wellHi.r, strip.wellHi.g, strip.wellHi.b);
            glUniform3f (glGetUniformLocation (id, "lo"), strip.wellLo.r, strip.wellLo.g, strip.wellLo.b);
            glUniform3f (glGetUniformLocation (id, "shade"), strip.shade.r, strip.shade.g, strip.shade.b);
            glUniform3f (glGetUniformLocation (id, "weights"), 0.35f, 0.7f, 0.4f);
            texturedQuad (strip.area.expanded (2.0f), false);
        }
        gpu->wave->use();
        const GLuint id = gpu->wave->getProgramID();
        lightTextures (id, 2);
        glUniform3f (glGetUniformLocation (id, "tint"), strip.tint.r, strip.tint.g, strip.tint.b);
        glUniform1f (glGetUniformLocation (id, "alpha"), 0.7f * (1.0f - stripWaveDimmest * std::clamp (strip.dim, 0.0f, 1.0f)));
        glUniform1f (glGetUniformLocation (id, "litAmount"), stripOnWave);
        glUniform1f (glGetUniformLocation (id, "fade"), std::clamp (strip.alpha, 0.0f, 1.0f));
        glUniform1i (glGetUniformLocation (id, "wave"), 0);
        for (int n = 0; n < strip.numWaves && n < gss::maxPieces; ++n)
        {
            const auto& w = strip.waves[static_cast<std::size_t> (n)];
            const auto& g = gpu->waves[si * static_cast<std::size_t> (gss::maxPieces) + static_cast<std::size_t> (n)];
            if (g.tex == 0 || g.key == nullptr || w.area.isEmpty())
                continue;
            glActiveTexture (GL_TEXTURE0);
            glBindTexture (GL_TEXTURE_2D, g.tex);
            glUniform1f (glGetUniformLocation (id, "gain"), g.gain);
            texturedQuad (w.area, false, w.from, w.to);
        }
    }
    glActiveTexture (GL_TEXTURE0);
    // ---- The motes, sharp, within each window's plot (as the window shows its light).
    glEnable (GL_BLEND);
    const GLenum lightBlend = s.ink ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE;  // (light adds; ink covers)
    glBlendFunc (GL_ONE, lightBlend);
    gpu->motes->use();
    {
        const GLuint id = gpu->motes->getProgramID();
        glUniform1f (glGetUniformLocation (id, "ink"), s.ink ? 1.0f : 0.0f);
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, mt.tex[0]);
        glUniform1i (glGetUniformLocation (id, "motes"), 0);
        glUniform2f (glGetUniformLocation (id, "viewport"), static_cast<float> (W), static_cast<float> (H));
        for (int wi = 0; wi < s.windows; ++wi)
        {
            const auto& w = s.window[static_cast<std::size_t> (wi)];
            if (w.thin || w.hidden)
                continue;
            setLook (id, w.look);
            const auto tl = dev (w.slab.getX(), w.slab.getY()), br = dev (w.slab.getRight(), w.slab.getBottom());
            glUniform4f (glGetUniformLocation (id, "slab"), tl.x, static_cast<float> (H) - br.y, br.x, static_cast<float> (H) - tl.y);
            glUniform1f (glGetUniformLocation (id, "bare"), w.bare ? 1.0f : 0.0f);
            texturedQuad (w.plot.withLeft (w.plot.getX() - gsslayout::railWidth), false);  // (with the rails' strip)
        }
        // (the tracks' strips: what sounds on them, as it is: no window's share)
        for (const auto& strip : s.strips)
        {
            if (strip.area.isEmpty() || strip.alpha <= 0.002f)
                continue;
            setLook (id, windowLight (0, false, 1.0f));
            const auto tl = dev (strip.area.getX(), strip.area.getY()), br = dev (strip.area.getRight(), strip.area.getBottom());
            glUniform4f (glGetUniformLocation (id, "slab"), tl.x, static_cast<float> (H) - br.y, br.x, static_cast<float> (H) - tl.y);
            glUniform1f (glGetUniformLocation (id, "bare"), 0.0f);
            texturedQuad (strip.area.reduced (2.0f, 1.5f), false);
        }
    }
    glActiveTexture (GL_TEXTURE0);
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, lightBlend);
    glEnable (GL_PROGRAM_POINT_SIZE);
    gpu->beads->use();
    {
        const GLuint id = gpu->beads->getProgramID();
        glUniform1f (glGetUniformLocation (id, "ink"), s.ink ? 1.0f : 0.0f);
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, lt.tex[1]);
        glUniform1i (glGetUniformLocation (id, "field"), 0);
        glUniform2f (glGetUniformLocation (id, "viewport"), static_cast<float> (W), static_cast<float> (H));
        glUniform1f (glGetUniformLocation (id, "slope"), GlintBand::slope);
        glUniform1f (glGetUniformLocation (id, "sigma"), GlintBand::sigmaPx);
        glUniform1f (glGetUniformLocation (id, "amp"), 0.5f + s.contrast * 2.2f);
        glUniform1f (glGetUniformLocation (id, "time"), static_cast<float> (std::fmod (s.time, 3600.0)));
        glUniform1f (glGetUniformLocation (id, "pointSize"), std::max (1.0f, k));
        glUniform1f (glGetUniformLocation (id, "starFrame"), static_cast<float> (std::floor (std::fmod (s.time, 3600.0) * 3.0)));
        for (int wi = 0; wi < s.windows * Scene::maxPieces; ++wi)
        {
            const auto& w = s.window[static_cast<std::size_t> (wi / Scene::maxPieces)];
            const int pi = wi % Scene::maxPieces;
            if (pi >= w.numPieces || w.hidden)
                continue;
            const auto& piece = w.pieces[static_cast<std::size_t> (pi)];
            const auto& g = gpu->windows[static_cast<std::size_t> (wi)];
            const auto shown = static_cast<GLsizei> (std::lround (static_cast<double> (g.beadCount) * std::clamp (piece.beadsShown, 0.0f, 1.0f)));
            if (shown <= 0 || w.thin)
                continue;
            setLook (id, w.look);
            glUniform1f (glGetUniformLocation (id, "bare"), w.bare ? 1.0f : 0.0f);
            const auto area = piece.clip.isEmpty() ? w.plot : piece.clip;  // (the sample's clip on the timeline)
            const auto tl = dev (area.getX(), area.getY()), br = dev (area.getRight(), area.getBottom());
            glUniform4f (glGetUniformLocation (id, "plotDev"), tl.x, tl.y, br.x - tl.x, br.y - tl.y);
            glUniform4f (glGetUniformLocation (id, "plotDesign"), area.getX() - w.slab.getX(), area.getY() - w.slab.getY(), area.getWidth(),
                         area.getHeight());
            glUniform2f (glGetUniformLocation (id, "shown"), piece.clipFrom, piece.clipTo);
            glUniform1f (glGetUniformLocation (id, "slabWidth"), w.slab.getWidth());
            glUniform1f (glGetUniformLocation (id, "glintX"), w.glintX);
            glUniform1f (glGetUniformLocation (id, "glintOn"), std::clamp (s.glint, 0.0f, 1.0f));
            glUniform1f (glGetUniformLocation (id, "starEvery"), static_cast<float> (std::max (1, shown / 36)));
            glBindBuffer (GL_ARRAY_BUFFER, g.beadVbo);
            const GLsizei stride = 7 * sizeof (float);
            glEnableVertexAttribArray (0);
            glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
            for (GLuint a = 1; a < 6; ++a)
            {
                glEnableVertexAttribArray (a);
                glVertexAttribPointer (a, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*> ((a + 1) * sizeof (float)));
            }
            const float modes[3] { 0.0f, 1.0f, 2.0f };
            for (float mode : modes)
            {
                if ((mode == 1.0f && ! bloom) || (mode == 2.0f && (! stars || s.ink)))  // (no stars of ink)
                    continue;
                glUniform1f (glGetUniformLocation (id, "mode"), mode);
                glDrawArrays (GL_POINTS, 0, shown);
            }
            for (GLuint a = 0; a < 6; ++a)
                glDisableVertexAttribArray (a);
        }
    }
    glDisable (GL_PROGRAM_POINT_SIZE);
    // ---- The position cursor: a thin warm line down the plot (brighter while auditioning).
    for (int wi = 0; wi < s.windows; ++wi)
    {
        const auto& w = s.window[static_cast<std::size_t> (wi)];
        if (w.thin || w.hidden || w.cursorX < 0.0f || w.cursorX > w.plot.getWidth())
            continue;
        const Rgb c = lightAt (0.33f);
        const float x = w.plot.getX() + w.cursorX, level = w.cursorActive ? 0.75f : 0.4f;
        const float half = std::max (0.5f, 0.6f / std::max (0.1f, k));
        quad (x - half, w.plot.getY(), x + half, w.plot.getBottom(), 1.0f, 1.0f, c, level, 1.0f, 0.0f, 0.0f, 3.0f);
        quad (x - 6.0f, w.plot.getY(), x + 6.0f, w.plot.getBottom(), 2.5f, 1.0f, c, level, 0.08f, 0.0f, 0.0f, 1.0f);
    }
    // ---- The strips' playheads: each layer's a fine line, its ends fading; taller and brighter for
    // a moment at its layer's attack.
    for (const auto& strip : s.strips)
    {
        if (strip.area.isEmpty() || strip.alpha <= 0.002f)
            continue;
        const float half = std::max (0.5f, 0.65f / std::max (0.1f, k));
        for (const auto& tick : strip.ticks)
        {
            const float flare = attackFlash (s.time, tick.attackAt), hh = tick.halfHeight * (1.0f + 0.7f * flare);
            // (within its strip, as the software view's)
            const float y0 = std::max (strip.area.getY() + 2.0f, tick.y - hh), y1 = std::min (strip.area.getBottom() - 2.0f, tick.y + hh);
            if (y1 > y0)
                quad (tick.x - half, y0, tick.x + half, y1, 1.0f, 1.0f, lightAt (tick.light), tick.level * (1.0f + 0.5f * flare) * strip.alpha, stripLine, 0.0f, 0.0f, 3.0f);
        }
    }
    quadsInk = s.ink ? 1.0f : 0.0f;
    glBlendFunc (GL_ONE, lightBlend);
    drawQuads();
    drawControls (s, W, H, k, dev);
    glDisable (GL_BLEND);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    glUseProgram (0);
    if (timing)
    {
        glEndQuery (GL_TIME_ELAPSED);
        ++queriesIssued;
    }
    // The governor: this frame's interval, or the GPU time of the oldest frame whose result is in.
    {
        const float dueMs = static_cast<float> (1000.0 * refreshSec * paceEvery);
        const double interval = lastGovernorFrame > 0.0 ? frameNow - lastGovernorFrame : 0.0;
        lastGovernorFrame = frameNow;
        if (gpuTiming)
        {
            if (queryAt < queriesIssued)
            {
                const GLuint q = timeQueries[static_cast<std::size_t> (queryAt % static_cast<int> (timeQueries.size()))];
                GLint ready = 0;
                glGetQueryObjectiv (q, GL_QUERY_RESULT_AVAILABLE, &ready);
                GLuint64 ns = 0;
                if (ready != 0)
                {
                    glGetQueryObjectui64v (q, GL_QUERY_RESULT, &ns);
                    ++queryAt;
                }
                if (ns > 0)  // (0: no time to go by, an error or a disjoint)
                {
                    governor.frame (frameNow, static_cast<float> (static_cast<double> (ns) * 1.0e-6), dueMs, false);
                    if (logFrames)
                        gpuFrames.add (static_cast<float> (static_cast<double> (ns) * 1.0e-6));
                }
            }
        }
        else if (interval > 0.0)
            governor.frame (frameNow, static_cast<float> (interval * 1000.0), dueMs, true);
    }

    if (snapshotWanted.exchange (false))
    {
        std::vector<std::uint8_t> pixels (static_cast<std::size_t> (W) * static_cast<std::size_t> (H) * 4);
        glPixelStorei (GL_PACK_ALIGNMENT, 1);
        glReadPixels (0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        juce::Image image (juce::Image::RGB, W, H, false);
        {
            juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                {
                    const auto* p = pixels.data() + (static_cast<std::size_t> (H - 1 - y) * static_cast<std::size_t> (W) + static_cast<std::size_t> (x)) * 4;
                    data.setPixelColour (x, y, juce::Colour (p[0], p[1], p[2]));
                }
        }
        const std::lock_guard<std::mutex> lock (snapshotLock);
        snapshot = image;
    }
    frames.fetch_add (1);
}

} // namespace gssvis
