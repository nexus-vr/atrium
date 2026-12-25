#version 320 es
precision mediump float;

uniform sampler2D image;

in vec2 uv;

out vec4 frag_color;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }

void
main()
{
  frag_color = texture(image, uv);
  if (frag_color.a < 0.5) discard;
  frag_color.rgb = srgb_to_linear(frag_color.rgb);
}
