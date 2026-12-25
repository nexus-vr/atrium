#version 320 es
precision mediump float;

uniform sampler2D texture0;
out vec4 outputColor;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }
in vec2 uv;

void
main()
{
  vec4 color = texture(texture0, uv);
  outputColor = vec4(srgb_to_linear(color.rgb), color.a);
}
