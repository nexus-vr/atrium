#version 320 es

uniform mat4 zMVP;
uniform mat4 local_model;  // the surface's top-left corner, y up, meters
uniform vec2 size;         // of the picture, meters
uniform vec2 offset;       // of the picture from that corner, meters
uniform float curve_center;
uniform float curve_radius;
layout(location = 0) in vec2 pos;  // (0, -1) .. (1, 0)
layout(location = 1) in vec2 uv_in;

out vec2 uv;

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
  gl_Position = zMVP * local_model * vec4(bend(pos * size + offset), 1);
  uv = uv_in;
}
