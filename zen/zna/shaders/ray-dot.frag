#version 320 es
precision mediump float;

// The pointer dot: a dark centre in a white ring, with a thin dark rim so the
// ring still reads on light (Chalk) surfaces. `local` runs 0..1 to the rim.
// Around it another ring fills, clockwise from the top, while the pointer holds
// still: then it clicks (zen/input/click-assist.h).

uniform float ring;  // 0 to 1: how full it is; 0: there is none

in vec2 local;

out vec4 frag_color;

const vec3 dark = vec3(0.094, 0.094, 0.106);  // shadcn zinc-900
const vec3 white = vec3(0.98, 0.98, 0.98);
const vec3 rim = vec3(0.25, 0.25, 0.27);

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
  float r = length(local);
  if (r > 1.0) {
    float turn = fract(atan(local.x, local.y) / 6.2831853);
    if (r < 1.25 || r > 1.9 || turn > ring) discard;
    frag_color = vec4(warmed(r > 1.42 && r < 1.73 ? white : dark), 1.0);
    return;
  }
  float aa = max(fwidth(r), 0.01);
  vec3 color = mix(dark, white, smoothstep(0.56 - aa, 0.56 + aa, r));
  color = mix(color, rim, smoothstep(0.86 - aa, 0.86 + aa, r));
  frag_color = vec4(warmed(color), 1.0);
}
