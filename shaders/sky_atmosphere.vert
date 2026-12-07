#version 450 core

out vec2 vNdc;

void main() {
    vec2 ndc = vec2(
        (gl_VertexID == 1) ? 3.0 : -1.0,
        (gl_VertexID == 2) ? 3.0 : -1.0
    );
    vNdc = ndc;
    // Render strictly on the far plane (z = 1.0) so GL_LEQUAL rejects all covered pixels via early-Z
    gl_Position = vec4(ndc, 1.0, 1.0);
}
