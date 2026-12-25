#version 320 es
precision highp float;

// The frame of a floating window: a thin outline, the bar under it, round
// buttons beside that, and its title. All lengths in meters, rectangles are
// {left, top, right, bottom} measured from the panel's top-left corner with y
// downward. Colours are linear.
uniform vec4 panel_rect;
uniform float panel_radius;
uniform float lit[10];   // the bar and what follows: 1 while pointed at (or
                         // carried, locked, on, chosen); the glass: how dense
                         // it is, and [7] whether the image is on it
uniform vec2 handle;     // the corner the resize arc is at (1 right or bottom,
                         // -1 left or top), or 0: a short bar at an edge
uniform float locked;
uniform float restores;  // the window is maximized
uniform float agent_highlight;   // 1 while an AI acts on the window
uniform float appear;            // 0 -> 1 as a new window fades in
uniform float hovered;           // 1 while the ray is on the window
uniform float light;             // 0: Vanta (dark), 1: Chalk (light)
uniform sampler2D image;         // the title, or what is on the glass

in vec2 local;
flat in vec4 box;
flat in int part;
out vec4 frag_color;  // premultiplied alpha

const float THICK = 0.011;  // the bar and the resize handle (BAR_HEIGHT)
const float GAP = 0.010;    // from the window to the handle (RESIZE_GAP)

float pixel;   // how big one on screen is here
float radius;  // of a round button
vec2 at;       // where in it, in radii from its middle, y down

// one tone in Vanta or in Chalk
vec3
tone(float vanta, float chalk)
{
  return vec3(mix(vanta, chalk, light));
}

// Signed distance to a rounded rectangle: negative inside.
float
rounded_rect(vec2 p, vec4 rect, float radius)
{
  vec2 center = (rect.xy + rect.zw) * 0.5;
  vec2 half_size = (rect.zw - rect.xy) * 0.5;
  vec2 q = abs(p - center) - half_size + vec2(radius);
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// 1 inside, 0 outside, smooth across about one pixel on screen.
float
coverage(float distance)
{
  return 1.0 - smoothstep(-pixel, pixel, distance);
}

// A round button: a flat disc with a grey icon; `on`, the two change places.
vec4
button(float icon, vec3 grey, float on)
{
  vec3 disc = mix(tone(0.021, 0.75), tone(0.82, 0.023), on);
  vec3 ink = mix(grey, tone(0.008, 0.77), on);
  return vec4(mix(disc, ink, icon), 1.0) * coverage((length(at) - 1.0) * radius);
}

vec4
close_button()
{
  vec2 turned = vec2(at.x + at.y, at.x - at.y) * 0.70710678;
  float cross_d =
      min(rounded_rect(turned, vec4(-0.42, -0.075, 0.42, 0.075), 0.075),
          rounded_rect(turned, vec4(-0.075, -0.42, 0.075, 0.42), 0.075));
  return button(coverage(cross_d * radius), tone(0.355, 0.11), lit[1]);
}

vec4
minimize_button()
{
  float line = rounded_rect(at, vec4(-0.36, 0.085, 0.36, 0.235), 0.075);
  return button(coverage(line * radius), tone(0.355, 0.11), lit[5]) *
         mix(0.14, 1.0, hovered);
}

// a square; for a maximized window a smaller one in front of another
vec4
maximize_button()
{
  float square = abs(rounded_rect(at, vec4(-0.31, -0.31, 0.31, 0.31), 0.1));
  float front = rounded_rect(at, vec4(-0.37, -0.15, 0.15, 0.37), 0.1);
  float behind = rounded_rect(at, vec4(-0.15, -0.37, 0.37, 0.15), 0.1);
  float two = min(abs(front), max(abs(behind), 0.16 - front));
  float d = mix(square, two, restores) - 0.065;
  return button(coverage(d * radius), tone(0.355, 0.11), lit[6]) *
         mix(0.14, 1.0, hovered);
}

// the lock: free, a grey padlock with its shackle open (raised, one leg);
// locked, black and closed on a white disc, so it shows at a glance
vec4
lock_button()
{
  float body = rounded_rect(at, vec4(-0.36, -0.02, 0.36, 0.46), 0.08);
  float lift = mix(0.16, 0.0, locked);  // an open shackle rides higher
  float y = -0.02 - lift;
  float sr = 0.22, sw = 0.075;
  float arc = abs(length(at - vec2(0.0, y)) - sr) - sw;
  arc = mix(1.0, arc, step(at.y, y));  // upper half only
  float left_leg = rounded_rect(at, vec4(-sr - sw, y, -sr + sw, -0.02), sw);
  float right_leg = rounded_rect(at, vec4(sr - sw, y, sr + sw, -0.02), sw);
  right_leg = mix(1.0, right_leg, locked);  // open: the right leg is out
  float d = min(body, min(arc, min(left_leg, right_leg)));
  return button(coverage(d * radius), tone(0.672, 0.11), max(locked, lit[4]));
}

// kept above the others: an arrow up to a line
vec4
above_button()
{
  float line = rounded_rect(at, vec4(-0.34, -0.42, 0.34, -0.28), 0.07);
  float stem = rounded_rect(at, vec4(-0.07, -0.1, 0.07, 0.44), 0.07);
  vec2 turned = vec2(abs(at.x) + at.y + 0.1, abs(at.x) - at.y - 0.1) *
                0.70710678;  // from the arrow's tip, along an arm and across
  float arm = rounded_rect(turned, vec4(-0.07, -0.07, 0.36, 0.07), 0.07);
  float d = min(line, min(stem, arm));
  return button(coverage(d * radius), tone(0.672, 0.11), 1.0);
}

// Dots along a line: `along` it and `off` its middle, `every` so far, round of
// this size. (Signed distance to the nearest.)
float
dotted(float along, float off, float every, float size)
{
  return length(vec2((fract(along / every) - 0.5) * every, off)) - size;
}

// resize handle: dots around a corner, on straight along the edges; or beside
// an edge. Barely there until the ray is on the window; pointed at, a line
vec4
resize_handle()
{
  float d, dots;
  if (handle.x == 0.0) {
    d = rounded_rect(local, box, THICK * 0.5);
    vec2 middle = local - (box.xy + box.zw) * 0.5;
    bool wide = box.z - box.x > box.w - box.y;
    dots = max(d, dotted(wide ? middle.x : middle.y, wide ? middle.y : middle.x,
                      0.012, 0.0032));
  } else {
    vec2 corner = mix(panel_rect.xy, panel_rect.zw, step(0.0, handle));
    // from the middle of the corner's curve, outward
    vec2 q = (local - corner) * handle + vec2(panel_radius);
    float near = panel_radius + GAP;
    vec2 reach = box.zw - box.xy - (near + THICK);  // along each edge
    float ring = abs(length(q) - near - THICK * 0.5) - THICK * 0.5;
    ring = mix(1.0, ring, step(0.0, min(q.x, q.y)));
    float end = THICK * 0.5;  // round only at the far end
    d = min(ring,
        min(rounded_rect(q, vec4(near, -reach.y, near + THICK, end), end),
            rounded_rect(q, vec4(-reach.x, near, end, near + THICK), end)));
    // the way along it, from the middle of the curve
    float line = near + THICK * 0.5;
    float quarter = line * 0.7853982;
    vec2 way;  // along, off
    if (q.x > 0.0 && q.y > 0.0) {
      way = vec2(abs(atan(q.y, q.x) - 0.7853982) * line, length(q) - line);
    } else if (q.x > q.y) {
      way = vec2(quarter - q.y, q.x - line);
    } else {
      way = vec2(quarter - q.x, q.y - line);
    }
    dots = max(d, dotted(way.x + 0.006, way.y, 0.012, 0.0032));
  }
  d = mix(dots, d, lit[2]);
  float alpha = mix(mix(0.14, 0.92, hovered), 1.0, lit[2]);
  return vec4(mix(tone(0.15, 0.23), tone(0.638, 0.07), lit[2]), 1.0) *
         coverage(d) * alpha;
}

// the image, over this colour
vec3
picture(vec3 ground)
{
  vec4 here = textureLod(image, (local - box.xy) / (box.zw - box.xy), 0.0);
  // the headset takes colours as linear, so sRGB ones are decoded first
  vec3 ink = pow(here.rgb / max(here.a, 0.001), vec3(2.2));
  return mix(ground, ink, here.a);
}

vec4
title()
{
  float pill = coverage(rounded_rect(local, box, (box.w - box.y) * 0.5));
  vec3 ground = mix(tone(0.021, 0.71), tone(0.955, 0.011), lit[7]);
  return vec4(picture(ground), 1.0) * pill * 0.96;
}

// where there is no window: seen on white and on black
vec4
glass()
{
  if (lit[7] == 0.0) {
    // where a window will land: a pale plate in a ring of dots
    float d = rounded_rect(local, box, panel_radius);
    vec2 inner_min = box.xy + panel_radius, inner_max = box.zw - panel_radius;
    vec2 q = local - clamp(local, inner_min, inner_max);
    vec2 span = inner_max - inner_min;
    float along, whole;
    if (q.x != 0.0 && q.y != 0.0) {
      along = atan(abs(q.y), abs(q.x)) * panel_radius;
      whole = 1.5707963 * panel_radius;
    } else {
      bool flat_edge = min(local.y - box.y, box.w - local.y) <
                       min(local.x - box.x, box.z - local.x);
      along = flat_edge ? local.x - inner_min.x : local.y - inner_min.y;
      whole = flat_edge ? span.x : span.y;
    }
    float every = whole / max(floor(whole / 0.016 + 0.5), 1.0);
    float ring = coverage(dotted(along, d + 0.009, every, 0.0034));
    return vec4(tone(0.75, 0.10), 1.0) *
           max(ring, coverage(d) * lit[9] * 0.14);
  }
  vec3 colour = vec3(0.30);
  if (lit[7] > 0.0)
    colour = mix(picture(colour), tone(0.955, 0.011), hovered * 0.12);
  return vec4(colour, 1.0) * lit[9] *
         coverage(rounded_rect(local, box, panel_radius));
}

uniform mat4 look;  // night light and grey, for sRGB (all 0: none)

vec3
warmed(vec3 linear)
{
  if (look[3][3] == 0.0) return linear;
  vec3 color = pow(max(linear, 0.0), vec3(1.0 / 2.2));
  return pow(clamp((look * vec4(color, 1.0)).rgb, 0.0, 1.0), vec3(2.2));
}

void
main()
{
  vec2 size = fwidth(local);
  pixel = max(max(size.x, size.y), 1e-5);
  radius = max((box.w - box.y) * 0.5, 1e-5);
  at = (local - (box.xy + box.zw) * 0.5) / radius;
  // the AI's four-point sparkle, |x|^.5 + |y|^.5 = r^.5: concave sides
  vec2 star = sqrt(abs(at) / 0.58);
  float spark = star.x + star.y - 1.0;
  float spark_aa = max(fwidth(spark), 1e-5);

  vec4 color;
  if (part < 4) {
    // a thin outline (#262626 / Chalk #cac6c1) hugging the window: the panel reaches 2 mm past it (PANEL_MARGIN), the
    // outline runs from the window's edge 1.4 mm outward. While an AI acts on
    // the window: a stronger one, filling the 2 mm
    float d = rounded_rect(local, panel_rect, panel_radius);
    float outline = coverage(abs(d + 0.0013) - 0.0007);
    float ring = coverage(abs(d + 0.0011) - 0.0009);
    vec3 bright = lit[9] > 0.0 ? vec3(0.45) : tone(0.658, 0.043);
    color = vec4(mix(tone(0.019, 0.58), bright, agent_highlight), 1.0) *
            mix(outline, ring, agent_highlight) *
            (lit[9] > 0.0 && lit[7] == 0.0 ? 0.0 : 1.0);  // (glass() has dots)
  } else if (part == 4) {
    // window bar: quiet at rest, stronger when pointed at or carried
    float d = rounded_rect(local, box, THICK * 0.5);
    color = vec4(mix(tone(0.10, 0.36), tone(0.638, 0.07), lit[0]), 1.0) *
            coverage(d) * mix(0.92, 1.0, lit[0]);
  } else if (part == 5) {
    color = close_button();
  } else if (part == 6) {
    color = resize_handle();
  } else if (part == 7) {
    color = button(1.0 - smoothstep(-spark_aa, spark_aa, spark),
        tone(0.672, 0.11), lit[3]);
  } else if (part == 8) {
    color = lock_button();
  } else if (part == 9) {
    color = minimize_button();
  } else if (part == 10) {
    color = maximize_button();
  } else if (part == 11) {
    color = title();
  } else if (part == 12) {
    color = above_button();
  } else {
    color = glass();
  }
  if (color.a < 0.004) discard;

  // (premultiplied)
  color.rgb = warmed(color.rgb / color.a) * color.a;
  frag_color = color * appear;
}
