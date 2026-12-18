#version 440
layout(location=0) in vec2 vertex;
layout(location=1) in vec2 a;
layout(location=2) in vec2 b;
layout(location=3) in vec2 widthAngle;
layout(location=4) in uvec2 typeFlags;
layout(std140,binding=0) uniform Params { mat4 mvp; vec4 pixel; } u;
layout(location=0) out vec2 p;
layout(location=1) flat out vec4 shape;
layout(location=2) flat out uint kind;

void main() {
    kind = typeFlags.x;
    float halfWidth = widthAngle.x;
    float angle = widthAngle.y;
    float pad = u.pixel.x;
    vec2 world;
    shape = vec4(b, halfWidth, angle);
    if (kind == 0u) {
        vec2 delta = b-a;
        float len = length(delta);
        vec2 dir = len > 0.0 ? delta/len : vec2(1,0);
        p = vertex * (vec2(len*0.5,0) + halfWidth + pad);
        world = (a+b)*0.5 + mat2(dir,vec2(-dir.y,dir.x))*p;
        shape.x = len*0.5;
    } else if (kind == 3u) {
        // Bound the spine in a frame aligned with the angular bisector. In
        // this frame even a very short arc needs only its chord and sagitta.
        float mid = b.y + angle*0.5;
        float halfSweep = min(abs(angle)*0.5,3.14159265);
        float h = sin(halfSweep*0.5);
        float dx = b.x*h*h;
        float dy = b.x*sin(min(halfSweep,1.57079633));
        vec2 q = vec2(b.x-dx,0) + vertex*(vec2(dx,dy)+halfWidth+pad);
        float c = cos(mid), s = sin(mid);
        world = a + mat2(c,s,-s,c)*q;
        // Fold both directions onto the same symmetric arc in the fragment stage.
        // The upper endpoint also represents the angular cutoff for the spine.
        p = q;
        shape.y = b.x*cos(halfSweep);
        shape.w = b.x*max(0.0,sin(halfSweep));
    } else {
        p = kind == 4u ? vertex*b.x : vertex*(b+pad);
        float c = cos(angle), s = sin(angle);
        vec2 offset = mat2(c,s,-s,c)*p;
        if (typeFlags.y != 0u) offset.y = -offset.y;
        world = a + offset;
    }
    gl_Position = u.mvp * vec4(world,0,1);
}
