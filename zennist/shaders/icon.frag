#version 320 es
precision mediump float;

uniform sampler2D in_icon_texture;

in vec2 uv;
out vec4 out_color;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }

void
main()
{
  vec4 color = texture(in_icon_texture, uv);

  if (color.a < 0.5) discard;
  out_color = vec4(srgb_to_linear(color.rgb), color.a);
}
