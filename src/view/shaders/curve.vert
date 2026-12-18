#version 440
layout(location=0) in vec2 vertex;
layout(location=1) in vec2 anchor;
layout(location=2) in vec2 size;
layout(location=3) in vec2 widthAngle;
layout(location=4) in uvec2 typeFlags;
layout(location=5) in vec4 coefficients;
layout(std140,binding=0) uniform Params { mat4 mvp; vec4 pixel; } u;
layout(location=0) out vec4 bary;
void main() {
    float c = cos(widthAngle.y), s = sin(widthAngle.y);
    vec2 offset = mat2(c,s,-s,c)*(vertex*size.x);
    if (typeFlags.y != 0u) offset.y = -offset.y;
    gl_Position = u.mvp * vec4(anchor+offset,0,1);
    bary = coefficients;
}
