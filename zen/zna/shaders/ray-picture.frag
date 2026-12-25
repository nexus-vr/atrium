#version 320 es
precision mediump float;

// The app's own pointer beside the dot, and what you drag.

uniform sampler2D picture;

in vec2 uv;

out vec4 frag_color;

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
  vec4 color = texture(picture, uv);
  if (color.a < 0.5) discard;  // soft shadows would hide what is behind
  // the headset takes colours as linear (see view.frag)
  frag_color = vec4(warmed(pow(color.rgb / color.a, vec3(2.2))), 1.0);
}
