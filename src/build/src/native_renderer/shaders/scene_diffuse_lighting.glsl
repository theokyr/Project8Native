// Recovered diffuse lighting for B6CE960981B58CC2, 1E9F04DCBABD7AE5,
// 0D4F6E005F24DA71, 103EE3B9F99A45FE, 09B6799C6C48E5E8 and 9E393E5674A00503.
// The including shader supplies c(uint).
// The caller supplies the source normal; this polynomial does not normalize it.
vec3 scene_diffuse_lighting(vec3 n, vec3 directional_mask) {
    vec3 light = c(207).rgb + n.x * c(208).rgb;
    light += n.y * c(209).rgb + n.z * c(210).rgb;
    light += n.x * n.z * c(211).rgb;
    light += n.y * n.z * c(212).rgb;
    light += n.x * n.y * c(213).rgb;
    light += (n.z * n.z * c(255).x - c(255).y) * c(214).rgb;
    light += (n.x * n.x - n.y * n.y) * c(255).y * c(215).rgb;
    float facing = clamp(dot(n, -c(177).xyz), 0.0, 1.0);
    return light + facing * c(178).rgb * max(directional_mask, vec3(c(255).z));
}
