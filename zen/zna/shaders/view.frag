#version 320 es
precision mediump float;

// Of windows, popups and the mouse pointer. A uniform that was never set is 0.
uniform sampler2D view_image;
uniform float appear;     // 0 -> 1 as a new window fades in
uniform highp vec2 surface_px;  // the picture's size in surface pixels
uniform highp vec4 mark;  // where an AI just clicked: x, y (surface px),
                          // progress 0..1 (0 or less: none);
                          // w: the bell rang, 1 -> 0
uniform highp vec4 lens;  // the magnifier: x, y, radius (surface px), how much
                          // larger it shows things (0: none)
uniform highp vec4 panel;    // the window in its picture: left, top, right,
uniform highp float corner;  // bottom and how round it is (surface px, 0: not)
uniform mat4 look;        // night light and grey, for sRGB (all 0: none)
uniform float contrast;   // how much letters and lines stand out more

in highp vec2 uv;
out vec4 frag_color;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }

// A white line with a dark edge, so it shows on light and dark apps alike.
// d: how far this is from its middle, in surface pixels
vec3
draw_line(vec3 rgb, highp float d, float opacity)
{
  float aa = max(fwidth(d), 0.5);
  float line = 1.0 - smoothstep(1.5 - aa, 1.5 + aa, abs(d));
  float edge = 1.0 - smoothstep(3.0 - aa, 3.0 + aa, abs(d));
  rgb = mix(rgb, vec3(0.0), (edge - line) * 0.6 * opacity);
  return mix(rgb, vec3(0.955), line * opacity);  // #fafafa, linear
}

void
main()
{
  highp vec2 at = uv;
  highp float rim = 0.0;
  if (lens.w > 0.0) {
    highp vec2 from_middle = uv * surface_px - lens.xy;
    rim = length(from_middle) - lens.z;
    if (rim < 0.0) at = (lens.xy + from_middle / lens.w) / surface_px;
  }

  vec4 color = texture(view_image, at);
  if (color.a < 0.5) {  // drop soft shadows: they would hide what is behind
    discard;
  }
  if (contrast > 0.0 && surface_px.x > 0.0) {
    // further from the colour around it, be that light or dark
    highp vec2 near = 2.5 / surface_px;
    vec3 around = texture(view_image, at + vec2(near.x, 0.0)).rgb +
                  texture(view_image, at - vec2(near.x, 0.0)).rgb +
                  texture(view_image, at + vec2(0.0, near.y)).rgb +
                  texture(view_image, at - vec2(0.0, near.y)).rgb;
    color.rgb += contrast * (color.rgb - around / 4.0);
  }
  if (mark.w > 0.0) {  // what is dark turns white and what is light black
    float dark = step(dot(color.rgb, vec3(0.299, 0.587, 0.114)), 0.5 * color.a);
    color.rgb = mix(color.rgb, vec3(dark * color.a), 0.7 * mark.w);
  }
  if (look[3][3] > 0.0) color = look * color;
  color.rgb = clamp(color.rgb, 0.0, 1.0);

  vec3 rgb = srgb_to_linear(color.rgb);
  if (lens.w > 0.0) rgb = draw_line(rgb, rim, 1.0);
  if (mark.z > 0.0) {
    // a ring that grows from 8 to 26 px and fades
    float left = (1.0 - mark.z) * (1.0 - mark.z);
    highp float d =
        length(uv * surface_px - mark.xy) - mix(8.0, 26.0, 1.0 - left);
    rgb = draw_line(rgb, d, left);
  }
  float inside = 1.0;
  if (corner > 0.0) {
    highp vec2 p = uv * surface_px;
    highp vec2 q = abs(p - (panel.xy + panel.zw) * 0.5) -
                   (panel.zw - panel.xy) * 0.5 + corner;
    // only the corners: along its edges the picture ends by itself
    if (min(q.x, q.y) > 0.0) {
      highp float d = length(q) - corner;
      highp float aa = max(fwidth(d), 0.5);
      inside = 1.0 - smoothstep(-aa, aa, d);
      if (inside < 0.004) discard;
    }
  }
  frag_color = vec4(rgb, color.a) * appear * inside;
}
