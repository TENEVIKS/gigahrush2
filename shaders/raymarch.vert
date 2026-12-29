#version 450
layout(push_constant) uniform Push { mat4 viewProj; } pc;
layout(location = 0) out vec4 vNear;
layout(location = 1) out vec4 vFar;

void main() {
    vec2 ndc = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2)) * 2.0 - 1.0;
    mat4 back = inverse(pc.viewProj);
    vNear = back * vec4(ndc, 0.0, 1.0);
    vFar = back * vec4(ndc, 1.0, 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
