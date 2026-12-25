#version 320 es

uniform mat4 zMVP;
uniform mat4 local_model;  // origin: the panel's top-left corner, y up
uniform vec4 panel_rect;   // meters, {left, top, right, bottom}, y downward
uniform vec4 parts[10];    // likewise: the bar (region 4) and what follows
uniform float panel_inset;  // width of the visible glass border
uniform float curve_center;  // in the panel's x, meters
uniform float curve_radius;

// The outline is drawn only as a border around the window (the window covers
// the rest); then come the bar, the buttons, the title: a rectangle for each,
// chosen per vertex by `region`.
layout(location = 0) in vec2 corner;  // (0, 0) top-left .. (1, 1)
layout(location = 1) in float region;

out vec2 local;  // meters from the panel's top-left corner, y downward
flat out vec4 box;  // this part's rectangle
flat out int part;

// Bends the flat window around a vertical axis at x = curve_center, z =
// curve_radius (see ZN_VIEW_CURVE_RADIUS): its sides come towards you. Keeps
// lengths along the curve, so the picture isn't stretched.
vec3
bend(vec2 p)
{
  if (curve_radius <= 0.0) return vec3(p, 0);
  float angle = (p.x - curve_center) / curve_radius;
  return vec3(curve_center + curve_radius * sin(angle), p.y,
      curve_radius * (1.0 - cos(angle)));
}

void
main()
{
  vec4 inner = panel_rect + vec4(panel_inset, panel_inset, -panel_inset,
                                -panel_inset);
  part = int(region + 0.5);
  vec4 rect;
  float lift = 0.0;
  if (part == 0) {  // top strip
    rect = vec4(panel_rect.xy, panel_rect.z, inner.y);
  } else if (part == 1) {  // bottom strip
    rect = vec4(panel_rect.x, inner.w, panel_rect.zw);
  } else if (part == 2) {  // left strip
    rect = vec4(panel_rect.x, inner.y, inner.x, inner.w);
  } else if (part == 3) {  // right strip
    rect = vec4(inner.z, inner.y, panel_rect.z, inner.w);
  } else {
    rect = parts[part - 4];
    // with room to anti-alias
    if (rect.z > rect.x) rect += vec4(-0.002, -0.002, 0.002, 0.002);
    // the title and, in the overview, close are on the window: in front of it
    if ((part == 11 || part == 5) && rect.y < panel_rect.w) lift = 0.006;
  }
  box = part < 4 ? rect : parts[part - 4];

  local = mix(rect.xy, rect.zw, corner);
  gl_Position = zMVP * local_model *
                vec4(bend(vec2(local.x, -local.y)) + vec3(0, 0, lift), 1);
}
