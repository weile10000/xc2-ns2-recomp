// SPDX-License-Identifier: GPL-3.0-or-later
#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_fade;

layout(set = 0, binding = 0) uniform sampler2D u_depth;

layout(push_constant) uniform PC {
    mat4 vp;
    vec4 color;      // rgb = base tint, a = master opacity
    vec4 anim;       // x = time_sec, y = reveal_dist_m, z = occluded_alpha, w = has_depth
    vec4 depth_info; // x = 1/W, y = 1/H, z = depth_flip_y, w = depth_reverse_z
} pc;

layout(location = 0) out vec4 out_color;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

void main() {
    float u = v_uv.x;        // [-1, +1] across ribbon width
    float au = abs(u);
    float dist_m = v_uv.y;   // meters along path from player

    // Smooth sweep-out reveal animation from player's feet
    float reveal = smoothstep(pc.anim.y, pc.anim.y - 6.0, dist_m);
    float env = v_fade * reveal;
    if (env <= 0.004) discard;

    // 1. XC3-inspired ethereal energy ribbon:
    //    - sleek white-hot central filament
    //    - smooth inner aura
    //    - wide feathered outer halo (zero hard borders)
    float core  = exp(-pow(au / 0.14, 2.0));
    float inner = exp(-pow(au / 0.42, 2.0));
    float halo  = pow(clamp(1.0 - smoothstep(0.0, 1.0, au), 0.0, 1.0), 2.2);

    // 2. Forward-flowing comet-like energy pulses with delicate feather wake (no chunky geometric blocks)
    float speed = 7.2;
    float spacing = 4.2;
    float ph = fract((dist_m + au * 0.36 - pc.anim.x * speed) / spacing);
    float comet_head = smoothstep(0.0, 0.09, ph) * smoothstep(0.68, 0.09, ph);
    float pulse = comet_head * inner;

    // Gentle travelling shimmer wave along the core
    float wave = 0.88 + 0.12 * sin(dist_m * 0.55 - pc.anim.x * 4.2);

    // 3. Procedural drifting aether motes inside the aura
    vec2 mote_uv = vec2(u * 4.5, dist_m * 0.85 - pc.anim.x * 3.1);
    vec2 cid = floor(mote_uv);
    vec2 fuv = fract(mote_uv) - 0.5;
    float rnd = hash21(cid);
    float motes = 0.0;
    if (rnd > 0.72) {
        vec2 offset = vec2(hash21(cid + 1.3) - 0.5, hash21(cid + 7.9) - 0.5) * 0.45;
        float d = length(fuv - offset);
        float twinkle = 0.55 + 0.45 * sin(pc.anim.x * 5.0 + rnd * 24.0);
        motes = smoothstep(0.24, 0.03, d) * twinkle * (1.0 - smoothstep(0.35, 0.92, au));
    }

    // Aegis Resonance: single sleek ribbon, whole-ribbon uniform dwell + river-tide sweep (34 s full cycle)
    // Pyra crimson -> Mythra gold -> tightly-hugging Pyra/Mythra silk roll (slow to brisk, ~7.5 s) -> serene Pneuma emerald -> crystal tide -> Pyra
    vec3 tint = pc.color.rgb;
    float aegis_mote_boost = 0.0;
    float birth_flash = 0.0;
    if (pc.color.r < -0.5) {
        float phase = fract(pc.anim.x / 34.0 - dist_m / 680.0);
        vec3 c_pyra   = vec3(1.00, 0.22, 0.33);
        vec3 c_mythra = vec3(1.00, 0.87, 0.46);
        vec3 c_pneuma = vec3(0.18, 0.94, 0.72);
        vec3 c_bridge = vec3(0.95, 0.98, 1.00);

        if (phase < 0.22) {
            // Pyra uniform dwell -> soft tide into Mythra
            float t = smoothstep(0.17, 0.22, phase);
            tint = mix(c_pyra, c_mythra, t);
        } else if (phase < 0.40) {
            // Mythra uniform dwell
            tint = c_mythra;
        } else if (phase < 0.62) {
            // Tightly-hugging double-sided silk roll (single sleek ribbon, slow -> brisk, ~7.5 s)
            float fp = clamp((phase - 0.40) / 0.22, 0.0, 1.0);
            float roll = 6.0 * fp + 22.0 * fp * fp * fp;
            float twist = dist_m * (0.18 + 0.28 * fp * fp);
            float theta = twist - roll;
            float side = u * cos(theta) * 1.35 + 0.55 * sin(theta);
            vec3 c_roll = mix(c_pyra, c_mythra, smoothstep(-0.65, 0.65, side));

            float enter_roll = smoothstep(0.0, 0.18, fp);
            float to_pneuma  = smoothstep(0.80, 1.00, fp);
            tint = mix(c_mythra, c_roll, enter_roll);
            tint = mix(tint, c_pneuma, to_pneuma);
            birth_flash = smoothstep(0.74, 0.88, fp) * (1.0 - smoothstep(0.90, 1.00, fp));
            aegis_mote_boost = enter_roll * (0.10 + 0.16 * fp);
        } else if (phase < 0.91) {
            // Pneuma extended serene dwell (~9.9 s)
            tint = c_pneuma;
            aegis_mote_boost = 0.24;
        } else if (phase < 0.955) {
            // Luminous crystal-white tide (prevents muddy green->red brown)
            float t = smoothstep(0.91, 0.955, phase);
            tint = mix(c_pneuma, c_bridge, t);
            aegis_mote_boost = (1.0 - t) * 0.24;
        } else {
            // Crystal-white tide -> Pyra crimson
            float t = smoothstep(0.955, 1.00, phase);
            tint = mix(c_bridge, c_pyra, t);
        }
    }

    // Combine layers with luminous XC3 energy balance (always one unified sleek ribbon)
    float lum_a = (halo * 0.24 + inner * 0.36 + core * 0.58) * wave + pulse * 0.46 + motes * (0.34 + aegis_mote_boost) + birth_flash * 0.12;
    float alpha = clamp(lum_a * pc.color.a * env, 0.0, 0.95);

    vec3 warm_core = mix(tint, vec3(1.0, 0.96, 0.92), 0.88);
    vec3 mid_glow  = mix(tint, vec3(1.0, 0.98, 0.98), 0.45);
    vec3 rgb = mix(tint, mid_glow, clamp(inner * 0.65 + pulse * 0.55, 0.0, 1.0));
    rgb = mix(rgb, warm_core, clamp(core * 0.85 + pulse * core * 0.35 + motes * 0.70, 0.0, 1.0));
    // Subtle luminous boost on core and comet heads (safe in both SDR and HDR composite)
    rgb *= (1.0 + 0.28 * core + 0.22 * pulse);
    rgb = mix(rgb, vec3(0.88, 1.0, 0.96), birth_flash * 0.38);

    // 4. Read-only soft depth fade against native 3D G-buffer depth
    if (pc.anim.w > 0.5) {
        vec2 suv = gl_FragCoord.xy * pc.depth_info.xy;
        if (pc.depth_info.z > 0.5) suv.y = 1.0 - suv.y;
        float scene_z = texture(u_depth, clamp(suv, vec2(0.001), vec2(0.999))).r;
        float frag_z = gl_FragCoord.z;
        bool rev_z = (pc.depth_info.w > 0.5 && pc.depth_info.w < 1.5) || (pc.depth_info.w > 2.5);
        float dz = rev_z ? (scene_z - frag_z) : (frag_z - scene_z); // > 0 when behind scene geometry
        float occ_t = smoothstep(0.00004, 0.00045, dz);
        alpha *= mix(1.0, pc.anim.z, occ_t);
        rgb *= mix(1.0, 0.78, occ_t);
    }

    if (alpha <= 0.004) discard;
    out_color = vec4(rgb, alpha);
}
