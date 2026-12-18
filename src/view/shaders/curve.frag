#version 440
layout(location=0) in vec4 bary;
layout(location=0) out vec4 color;
void main() {
    // Rational quadratic in barycentric coordinates: B^2 = 4 w^2 A C.
    // The sign selects the chord side (convex) or the tangent side (concave).
    float f = (bary.y*bary.y - 4.0*bary.w*bary.w*bary.x*bary.z)*sign(bary.w);
    float aa = max(fwidth(f), 1e-8);
    color = vec4(1.0-smoothstep(-0.5*aa,0.5*aa,f));
}
