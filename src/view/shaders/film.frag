#version 440
layout(location=0) in vec2 qt_TexCoord0;
layout(location=0) out vec4 fragColor;
layout(std140,binding=0) uniform Params { mat4 qt_Matrix; float qt_Opacity; float negative; } u;
layout(binding=1) uniform sampler2D source;
void main() {
    vec4 mask = texture(source, qt_TexCoord0);
    float coverage = u.negative > 0.5 ? mask.g*(1.0-mask.r) : mask.r;
    fragColor = vec4(0.91,0.66,0.29,1.0)*coverage*u.qt_Opacity;
}
