#version 320 es

uniform mat4 zMVP;
uniform mat4 local_model;  // the picture's top-left corner, y up, meters
uniform vec2 size;         // meters
layout(location = 0) in vec2 pos;  // (0, -1) .. (1, 0)

out vec2 uv;

void
main()
{
  gl_Position = zMVP * local_model * vec4(pos * size, 0, 1);
  uv = vec2(pos.x, -pos.y);
}
