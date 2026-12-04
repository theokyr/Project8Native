#version 450
// Test-only fragment for the vertex register-image ABI.
//
// A translated vertex program exports the guest's interpolators, so this probe
// reads one of them and reduces it to a binary result. A threshold makes the
// expectation immune to any colour-space conversion the material path applies:
// the case is "did the exported lane arrive above or below 0.5", which no
// conversion can flip.
layout(location=0) in vec4 retail_o0;
layout(location=0) out vec4 output_color;
void main() {
    output_color=vec4(step(0.5,retail_o0.x),0.0,0.0,1.0);
}
