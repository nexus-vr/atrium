#version 320 es
precision mediump float;

uniform mat4 zModel;
uniform mat4 zView;
uniform mat4 zProjection;
uniform mat4 local_model;
uniform float ring;  // see ray-dot.frag
layout(location = 0) in vec4 local_position;

out vec2 local;

void
main()
{
  local = local_position.xy * (ring > 0.0 ? 1.9 : 1.0);
  gl_Position =
      zProjection * zView * zModel * local_model * vec4(local, local_position.zw);
}
