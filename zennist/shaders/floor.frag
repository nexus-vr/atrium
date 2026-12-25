#version 320 es
precision mediump float;

// The floor: a flat colour with a pattern (dots or grid lines) that fades
// out toward the edge. Colours and sizes come from the environment.
uniform sampler2D floor_texture;  // unused; kept so the texture binding works
uniform vec3 floor_base;   // sRGB
uniform vec3 floor_mark;   // the dots / lines, sRGB
uniform vec3 floor_style;  // x: 0 none, 1 dots, 2 grid; y: spacing; z: size
uniform vec3 floor_fade;   // x: fade starts, y: gone by (m from the centre)

in vec4 pos;
in vec2 uv;
out vec4 out_color;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }

void
main()
{
  float spacing = floor_style.y;
  float size = floor_style.z;
  float mark = 0.0;
  if (floor_style.x > 1.5) {  // grid lines
    vec2 g = abs(fract(pos.xz / spacing + 0.5) - 0.5) * spacing;
    float d = min(g.x, g.y);
    float blur = fwidth(d);
    mark = 1.0 - smoothstep(size - blur, size + blur, d);
  } else if (floor_style.x > 0.5) {  // dots
    vec2 cell = fract(pos.xz / spacing) - 0.5;
    float d = length(cell) * spacing;
    float blur = fwidth(d);
    mark = 1.0 - smoothstep(size - blur, size + blur, d);
  }
  float fade = 1.0 - smoothstep(floor_fade.x, floor_fade.y, length(pos.xz));
  out_color = vec4(srgb_to_linear(mix(floor_base, floor_mark, mark * fade)), 1.0);
}
