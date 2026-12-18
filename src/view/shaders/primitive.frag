#version 440
layout(location=0) in vec2 p;
layout(location=1) flat in vec4 shape;
layout(location=2) flat in uint kind;
layout(location=0) out vec4 color;
void main() {
    float d = -1.0;
    if (kind == 0u) {
        d = length(vec2(max(abs(p.x)-shape.x,0.0),p.y))-shape.z;
    } else if (kind == 1u) {
        d = length(p)-shape.x;
    } else if (kind == 2u) {
        vec2 q = abs(p)-shape.xy;
        d = length(max(q,0.0))+min(max(q.x,q.y),0.0);
    } else if (kind == 3u) {
        vec2 q = vec2(p.x,abs(p.y));
        vec2 tip = shape.yw;
        bool onSpine = q.x*tip.y >= q.y*tip.x;
        d = (onSpine ? abs(length(q)-shape.x) : length(q-tip)) - shape.z;
    }
    float aa = max(fwidth(d),1e-8);
    float coverage = kind == 4u ? 1.0 : 1.0-smoothstep(-0.5*aa,0.5*aa,d);
    color = vec4(coverage);
}
