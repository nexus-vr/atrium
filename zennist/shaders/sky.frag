#version 320 es
precision highp float;  // the picture's texture coordinates need it

// The room's sky: an equirectangular picture (the environment's sky.jpg),
// or a gradient (Vanta: near-black overhead, a soft lift at the horizon).
uniform sampler2D sky_texture;
uniform vec3 sky_mode;  // x: 1 = the picture, 0 = the gradient; y: brightness
uniform vec3 zenith;    // sRGB
uniform vec3 horizon;
uniform vec3 below;

in vec4 pos;
in vec2 uv;
out vec4 out_color;

// The headset brightens what it is sent (it treats colours as linear and
// encodes them for display), so sRGB colours are decoded first to show true.
vec3 srgb_to_linear(vec3 c) { return pow(c, vec3(2.2)); }

void
main()
{
  vec3 d = normalize(pos.xyz);
  vec3 color;
  if (sky_mode.x > 0.5) {
    // straight ahead (-z) is the middle of the picture; its top is overhead.
    // No mipmaps, so the wrap of atan at the back needs no care.
    vec2 st = vec2(atan(d.x, -d.z) * 0.15915494 + 0.5,
        acos(clamp(d.y, -1.0, 1.0)) * 0.31830989);
    color = texture(sky_texture, st).rgb;
  } else {
    float y = d.y;
    color = y >= 0.0 ? mix(horizon, zenith, smoothstep(0.0, 0.45, y))
                     : mix(horizon, below, smoothstep(0.0, 0.25, -y));
  }
  color *= sky_mode.y;  // dimmed while a film plays (theatre)
  // a touch of noise hides the banding of a dark gradient in 8 bits
  float noise = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
  out_color = vec4(srgb_to_linear(color) + (noise - 0.5) / 255.0, 1.0);
}
