// SPDX-License-Identifier: GPL-3.0-or-later
// CPU pose, expression and camera state. Caller holds the studio lock.
struct StudioMotion {
    std::atomic<bool>& dirty_;
    CameraPreset preset_ = CameraPreset::Full;
    CameraMode camera_mode_ = CameraMode::Studio;
    StudioTheme theme_ = StudioTheme::Obsidian;
    ExpressionMode expression_mode_ = ExpressionMode::Auto;
    bool voice_speaking_ = false;
    float voice_env_ = 0.f;
    float voice_env_smooth_ = 0.f;
    float voice_phase_ = 0.f;
    VoiceMood voice_mood_ = VoiceMood::None;
    bool root_lock_ = false;
    float theme_time_ = 0.f;
    float viewport_aspect_ = static_cast<float>(kViewportW) / static_cast<float>(kViewportH);
    Vec3 base_center_{};
    float model_radius_ = 1.0f;
    Vec3 cam_target_{};
    float cam_yaw_ = -0.35f;
    float cam_pitch_ = 0.14f;
    float cam_dist_ = 3.0f;
    Vec3 goal_target_{};
    float goal_yaw_ = -0.35f;
    float goal_pitch_ = 0.14f;
    float goal_dist_ = 3.0f;
    bool cam_moving_ = false;
    float cam_min_dist_ = 0.3f;
    float cam_max_dist_ = 20.f;

    // Live spring bone-tracking follow camera state
    Vec3 follow_offset_{};
    Vec3 follow_vel_{};
    float follow_dist_boost_ = 0.f;
    float follow_boost_vel_ = 0.f;

    // Confront (受击位置) anchored eye state
    bool confront_anchored_ = false;
    Vec3 confront_eye_{};
    Vec3 confront_eye_vel_{};

    // Resonance reveal sweep state
    bool resonance_active_ = false;
    bool resonance_orbit_ = false;
    float resonance_t_ = 0.f;
    Vec3 res_start_target_{};
    float res_start_yaw_ = 0.62f;
    float res_start_pitch_ = -0.08f;
    float res_start_dist_ = 1.0f;
    Vec3 res_end_target_{};
    float res_end_yaw_ = -0.36f;
    float res_end_pitch_ = 0.13f;
    float res_end_dist_ = 2.5f;

    // External camera matrix override (e.g. stereo / VR eye injection; zero cost when disabled).
    ExternalCamera ext_cam_{};

    void advance(GpuBundle* active_b, float dt) {
        bool any_motion = false;

        // 1) Advance Resonance choreographed reveal / gentle cinematic orbit (yields on manual drag).
        if (active_b && camera_mode_ == CameraMode::Resonance) {
            if (resonance_active_) {
                resonance_t_ = std::min(1.0f, resonance_t_ + dt / 3.2f);
                const float u_arc = smoothstep01(resonance_t_);
                const float u_pull = smootherstep01(std::clamp((resonance_t_ - 0.14f) / 0.86f, 0.f, 1.f));
                cam_target_ = res_start_target_ + (res_end_target_ - res_start_target_) * u_pull;
                cam_yaw_ = res_start_yaw_ + (res_end_yaw_ - res_start_yaw_) * u_arc;
                cam_pitch_ = res_start_pitch_ + (res_end_pitch_ - res_start_pitch_) * u_pull;
                cam_dist_ = res_start_dist_ + (res_end_dist_ - res_start_dist_) * u_pull;
                goal_target_ = cam_target_;
                goal_yaw_ = cam_yaw_;
                goal_pitch_ = cam_pitch_;
                goal_dist_ = cam_dist_;
                cam_moving_ = false;
                any_motion = true;
                if (resonance_t_ >= 1.0f) {
                    resonance_active_ = false;
                    resonance_orbit_ = true;
                }
            } else if (resonance_orbit_ && (active_b->anim_playing || active_b->hover_on_stage)) {
                cam_yaw_ += 0.14f * dt;
                goal_yaw_ = cam_yaw_;
                any_motion = true;
            }
        }

        // 2) Smooth 0.25 s inertial camera damping (stops marking dirty once settled -> 0.00 ms GPU).
        if (cam_moving_) {
            const float k = 1.0f - std::exp(-16.0f * dt);
            cam_yaw_ += (goal_yaw_ - cam_yaw_) * k;
            cam_pitch_ += (goal_pitch_ - cam_pitch_) * k;
            cam_dist_ += (goal_dist_ - cam_dist_) * k;
            cam_target_ = cam_target_ + (goal_target_ - cam_target_) * k;

            const float eps_pos = std::max(1e-4f, model_radius_ * 2e-4f);
            const Vec3 dtgt = goal_target_ - cam_target_;
            const bool done = std::fabs(goal_yaw_ - cam_yaw_) < 2e-4f &&
                              std::fabs(goal_pitch_ - cam_pitch_) < 2e-4f &&
                              std::fabs(goal_dist_ - cam_dist_) < eps_pos &&
                              std::sqrt(dot3(dtgt, dtgt)) < eps_pos;
            if (done) {
                cam_yaw_ = goal_yaw_;
                cam_pitch_ = goal_pitch_;
                cam_dist_ = goal_dist_;
                cam_target_ = goal_target_;
                cam_moving_ = false;
            }
            any_motion = true;
        }

        if (!active_b) {
            if (any_motion) dirty_.store(true, std::memory_order_release);
            return;
        }
        GpuBundle& b = *active_b;

        if (b.hover_on_stage) {
            b.hover_phase = std::fmod(b.hover_phase + dt * 1.65f, 2.0f * kPi);
            any_motion = true;
        }

        // 3) Advance live .mot playback + 0.25–0.36 s local-TRS pose crossfade on transitions.
        if (b.anim_playing && b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size() &&
            b.main_part.asset) {
            const auto& ae = b.entries[static_cast<size_t>(b.active_entry)];
            if (ae.total_duration > 0.001f) {
                if (b.blend_active()) {
                    b.blend_elapsed += dt;
                    if (b.blend_elapsed >= b.blend_duration) {
                        b.blend_duration = 0.f;
                        b.blend_from_local.clear();
                    }
                }
                b.clip_time += dt;
                if (b.clip_time >= ae.total_duration) {
                    if (b.living_idle_mode && b.idle_base_entry >= 0 &&
                        static_cast<size_t>(b.idle_base_entry) < b.entries.size()) {
                        if (b.active_entry == b.idle_base_entry) {
                            b.clip_time = std::fmod(b.clip_time, ae.total_duration);
                            if (!b.idle_fidget_entries.empty() && ++b.idle_loop_count >= 2u) {
                                // Official XC2 living-character idle: after 2 base idle cycles, blend into next uniqueA/B/C!
                                begin_pose_blend_locked(b, 0.28f);
                                b.idle_loop_count = 0;
                                b.active_entry = b.idle_fidget_entries[b.next_fidget_idx % b.idle_fidget_entries.size()];
                                b.next_fidget_idx = (b.next_fidget_idx + 1u) % b.idle_fidget_entries.size();
                                b.active_cat = 0;
                                b.clip_time = 0.f;
                                b.active_stage = 0;
                            }
                        } else {
                            // Finished uniqueA/B/C fidget -> smoothly crossfade back to base idle breathing!
                            begin_pose_blend_locked(b, 0.28f);
                            b.active_entry = b.idle_base_entry;
                            b.active_cat = 0;
                            b.idle_loop_count = 0;
                            b.clip_time = 0.f;
                            b.active_stage = 0;
                        }
                    } else if (ae.loop) {
                        b.clip_time = std::fmod(b.clip_time, ae.total_duration);
                    } else if (b.rest_return_entry >= 0 && b.rest_return_entry != b.active_entry &&
                               static_cast<size_t>(b.rest_return_entry) < b.entries.size()) {
                        // Multi-stage Art / Special / Hit finished -> graceful 0.26-0.36 s crossfade back to btidle!
                        const float hdisp = std::hypot(b.live_raw_delta.x, b.live_raw_delta.z);
                        const float blend_dur = std::clamp(0.26f + hdisp * 0.04f, 0.26f, 0.36f);
                        begin_pose_blend_locked(b, blend_dur);
                        b.active_entry = b.rest_return_entry;
                        b.active_cat = infer_entry_category(b, b.active_entry);
                        b.clip_time = 0.f;
                        b.active_stage = 0;
                        scan_clip_strike_apex_locked(b);
                    } else {
                        b.clip_time = std::fmod(b.clip_time, ae.total_duration);
                    }
                }
                eval_bundle_pose_locked(b);
                any_motion = true;
            }
        }

        // 3.5) Advance adaptive micro-expression engine (natural blink + mood morphs/FC_* bones + eye saccade + voice lip-sync).
        // Strictly idle (0.00 ms GPU) when body animation is paused, silent, and no expression transition is active.
        if (b.has_facial && (b.anim_playing || b.facial.transition_rem > 0.f || !b.facial.morphs_initialized ||
                             voice_speaking_ || voice_env_smooth_ > 1e-3f)) {
            bool facial_dirty = false;
            advance_facial_state_locked(b, dt, facial_dirty);
            if (facial_dirty) {
                apply_facial_to_bundle_locked(b);
                any_motion = true;
            }
        }

        // 4) Critically-damped spring follow camera chasing 100% live 3D torso/head displacement
        //    (full vertical Y follow + aerial distance pullback so sky-high Specials never crop the character).
        const Vec3 follow_goal = b.is_rigged_actor ? b.live_world_delta : Vec3{0.f, 0.f, 0.f};
        const float elev = std::max(0.f, follow_goal.y);
        const float hdisp = std::hypot(follow_goal.x, follow_goal.z);
        float boost_goal = 0.f;
        if (b.is_rigged_actor && !resonance_active_ && !(camera_mode_ == CameraMode::Confront && confront_anchored_)) {
            const float boost_h = (hdisp > model_radius_ * 0.45f)
                ? std::min(model_radius_ * 0.68f, (hdisp - model_radius_ * 0.45f) * 0.30f)
                : 0.f;
            const float boost_y = (elev > 0.20f)
                ? std::min(model_radius_ * 1.40f, (elev - 0.20f) * 0.50f)
                : 0.f;
            boost_goal = std::max(boost_h, boost_y);
        }
        const float eps_f = std::max(1e-4f, model_radius_ * 2.5e-4f);
        const Vec3 fd = follow_goal - follow_offset_;
        const bool follow_busy = std::sqrt(dot3(fd, fd)) > eps_f ||
                                 std::sqrt(dot3(follow_vel_, follow_vel_)) > eps_f ||
                                 std::fabs(boost_goal - follow_dist_boost_) > eps_f ||
                                 std::fabs(follow_boost_vel_) > eps_f;
        if (follow_busy) {
            const float omega_xz = (camera_mode_ == CameraMode::Confront) ? 14.5f : 12.5f;
            const float omega_y = 18.5f; // snappy zero-overshoot vertical tracking for rapid skyward leaps
            damp_spring_1d(follow_offset_.x, follow_vel_.x, follow_goal.x, omega_xz, dt);
            damp_spring_1d(follow_offset_.y, follow_vel_.y, follow_goal.y, omega_y, dt);
            damp_spring_1d(follow_offset_.z, follow_vel_.z, follow_goal.z, omega_xz, dt);
            damp_spring_1d(follow_dist_boost_, follow_boost_vel_, boost_goal, 7.5f, dt);

            const Vec3 fd2 = follow_goal - follow_offset_;
            if (std::sqrt(dot3(fd2, fd2)) < eps_f &&
                std::sqrt(dot3(follow_vel_, follow_vel_)) < eps_f * 2.f &&
                std::fabs(boost_goal - follow_dist_boost_) < eps_f &&
                std::fabs(follow_boost_vel_) < eps_f * 2.f) {
                follow_offset_ = follow_goal;
                follow_vel_ = {0.f, 0.f, 0.f};
                follow_dist_boost_ = boost_goal;
                follow_boost_vel_ = 0.f;
            }
            any_motion = true;
        }

        // 5) Confront mode: anchor camera eye dead-ahead at the defender/impact position (受击位置)
        //    so lunging Arts/Specials charge straight into the lens instead of drifting off to the side.
        if (camera_mode_ == CameraMode::Confront && confront_anchored_) {
            const Vec3 goal_eye = compute_confront_eye_goal_locked(b);
            const Vec3 ed = goal_eye - confront_eye_;
            if (std::sqrt(dot3(ed, ed)) > eps_f || std::sqrt(dot3(confront_eye_vel_, confront_eye_vel_)) > eps_f) {
                damp_spring_1d(confront_eye_.x, confront_eye_vel_.x, goal_eye.x, 10.5f, dt);
                damp_spring_1d(confront_eye_.y, confront_eye_vel_.y, goal_eye.y, 14.0f, dt);
                damp_spring_1d(confront_eye_.z, confront_eye_vel_.z, goal_eye.z, 10.5f, dt);
                const Vec3 ed2 = goal_eye - confront_eye_;
                if (std::sqrt(dot3(ed2, ed2)) < eps_f &&
                    std::sqrt(dot3(confront_eye_vel_, confront_eye_vel_)) < eps_f * 2.f) {
                    confront_eye_ = goal_eye;
                    confront_eye_vel_ = {};
                }
                any_motion = true;
            }
        }

        // Advance procedural studio background clock ONLY while active motion exists (0.00 ms GPU when paused!).
        if (any_motion) {
            theme_time_ = std::fmod(theme_time_ + dt, 3600.f);
            dirty_.store(true, std::memory_order_release);
        }
    }

    static void extract_local_trs(const GpuPart& p, std::vector<Trs>& out) {
        const uint32_t nb = p.bone_count;
        out.resize(nb);
        if (nb == 0 || p.cur_model_mats.size() < static_cast<size_t>(nb) * 16u) return;
        std::vector<Mat4> inv_models(nb);
        for (uint32_t i = 0; i < nb; ++i) {
            Mat4 m{};
            std::memcpy(m.data(), p.cur_model_mats.data() + static_cast<size_t>(i) * 16u, 64);
            inv_models[i] = mat4_inverse_affine(m);
        }
        for (uint32_t i = 0; i < nb; ++i) {
            Mat4 m{};
            std::memcpy(m.data(), p.cur_model_mats.data() + static_cast<size_t>(i) * 16u, 64);
            const int32_t par = (i < p.bone_parents.size()) ? p.bone_parents[i] : -1;
            const Mat4 local = (par >= 0 && static_cast<uint32_t>(par) < nb)
                                   ? mat4_mul(inv_models[static_cast<uint32_t>(par)], m)
                                   : m;
            out[i] = mat4_to_trs(local);
        }
    }

    void begin_pose_blend_locked(GpuBundle& b, float duration) {
        if (duration <= 0.01f || b.main_part.bone_count == 0 ||
            b.main_part.cur_model_mats.size() < static_cast<size_t>(b.main_part.bone_count) * 16u ||
            b.main_part.bone_inv_binds.size() != b.main_part.bone_count) {
            b.blend_duration = 0.f;
            b.blend_from_local.clear();
            b.clip_strike_xz = {};
            b.clip_max_y = 0.f;
            return;
        }
        extract_local_trs(b.main_part, b.blend_from_local);
        b.blend_elapsed = 0.f;
        b.blend_duration = duration;
    }

    void update_live_track_delta_locked(GpuBundle& b) {
        if (!b.is_rigged_actor || b.track_bone_idx < 0 ||
            static_cast<size_t>(b.track_bone_idx + 1) * 16u > b.main_part.cur_model_mats.size()) {
            b.live_raw_delta = {};
            b.live_root_shift = {};
            b.live_world_delta = {};
            return;
        }
        const float max_d = std::max(18.0f, model_radius_ * 24.0f);
        auto clamp_delta = [&](Vec3 v) -> Vec3 {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return {};
            const float len = std::sqrt(dot3(v, v));
            return (len > max_d) ? (v * (max_d / len)) : v;
        };
        const float* m = b.main_part.cur_model_mats.data() + static_cast<size_t>(b.track_bone_idx) * 16u;
        Vec3 d_track = clamp_delta({m[12] - b.rest_track_pos.x, m[13] - b.rest_track_pos.y, m[14] - b.rest_track_pos.z});
        Vec3 raw = d_track;
        if (b.head_bone_idx >= 0 && b.head_bone_idx != b.track_bone_idx &&
            static_cast<size_t>(b.head_bone_idx + 1) * 16u <= b.main_part.cur_model_mats.size()) {
            const float* hm = b.main_part.cur_model_mats.data() + static_cast<size_t>(b.head_bone_idx) * 16u;
            const Vec3 d_head = clamp_delta({hm[12] - b.rest_head_pos.x, hm[13] - b.rest_head_pos.y, hm[14] - b.rest_head_pos.z});
            if (dot3(d_track, d_track) < 0.08f * 0.08f && dot3(d_head, d_head) > 0.30f * 0.30f) {
                // Fallback if track bone stayed grounded while character jumped/flew.
                raw = d_head;
            } else {
                // Blend torso + head 50/50 vertically so upright leaps track 100% Y and flips stay centered.
                raw = {
                    d_track.x * 0.70f + d_head.x * 0.30f,
                    d_track.y * 0.50f + d_head.y * 0.50f,
                    d_track.z * 0.70f + d_head.z * 0.30f,
                };
            }
        }
        b.live_raw_delta = raw;
        if (root_lock_) {
            const float hlen = std::hypot(raw.x, raw.z);
            const float deadzone = std::clamp(model_radius_ * 0.12f, 0.08f, 0.20f);
            if (hlen > deadzone) {
                const float excess = (hlen - deadzone) / hlen;
                b.live_root_shift = {-raw.x * excess, 0.f, -raw.z * excess};
            } else {
                b.live_root_shift = {};
            }
        } else {
            b.live_root_shift = {};
        }
        b.live_world_delta = b.live_raw_delta + b.live_root_shift;
    }

    void scan_clip_strike_apex_locked(GpuBundle& b) {
        b.clip_strike_xz = {};
        b.clip_max_y = 0.f;
        if (!b.is_rigged_actor || !b.main_part.asset || b.track_bone_idx < 0 ||
            b.active_entry < 0 || static_cast<size_t>(b.active_entry) >= b.entries.size()) {
            return;
        }
        const auto& ae = b.entries[static_cast<size_t>(b.active_entry)];
        if (ae.loop || ae.total_duration <= 0.05f) return;

        const uint32_t nb = b.main_part.bone_count;
        std::vector<float> tmp_models(static_cast<size_t>(nb) * 16u);
        constexpr int kSamples = 14;
        float best_z = -1e9f;
        Vec3 best_z_xz{};
        float best_r = 0.f;
        Vec3 best_r_xz{};
        float max_y = 0.f;
        for (int si = 0; si <= kSamples; ++si) {
            const float t_glob = ae.total_duration * (static_cast<float>(si) / static_cast<float>(kSamples));
            int32_t raw_clip = -1;
            float local_t = t_glob;
            float acc = 0.f;
            for (size_t k = 0; k < ae.segments.size(); ++k) {
                const float sd = ae.seg_durations[k];
                if (t_glob <= acc + sd || k + 1 == ae.segments.size()) {
                    raw_clip = ae.segments[k];
                    local_t = std::clamp(t_glob - acc, 0.f, sd);
                    break;
                }
                acc += sd;
            }
            if (raw_clip < 0) continue;
            if (ontos_eval_pose(b.main_part.asset, raw_clip, local_t, nullptr, tmp_models.data(), nb) != ONTOS_OK)
                continue;
            const float* m = tmp_models.data() + static_cast<size_t>(b.track_bone_idx) * 16u;
            const float dx = m[12] - b.rest_track_pos.x;
            const float dy = m[13] - b.rest_track_pos.y;
            const float dz = m[14] - b.rest_track_pos.z;
            if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)) continue;
            const float max_d = std::max(18.0f, model_radius_ * 24.0f);
            if (std::sqrt(dx * dx + dy * dy + dz * dz) > max_d) continue;
            max_y = std::max(max_y, dy);
            if (dz > best_z) {
                best_z = dz;
                best_z_xz = {dx, 0.f, dz};
            }
            const float r = std::hypot(dx, dz);
            if (r > best_r) {
                best_r = r;
                best_r_xz = {dx, 0.f, dz};
            }
        }
        b.clip_max_y = max_y;
        // Prefer the forward (+Z) strike apex so backsteps never place the Confront camera behind the character.
        if (best_z > 0.30f) {
            b.clip_strike_xz = best_z_xz;
        } else if (best_r > 0.45f) {
            b.clip_strike_xz = best_r_xz;
        }
    }

    Vec3 compute_confront_eye_goal_locked(const GpuBundle& b) const {
        const float base_stand = std::max(0.75f, model_radius_ * 2.25f);
        float dir_x = 0.f;
        float dir_z = 1.f;
        float strike_x = 0.f;
        float strike_z = 0.f;
        float stand_dist = base_stand;

        if (b.is_rigged_actor && !root_lock_) {
            const float slen = std::hypot(b.clip_strike_xz.x, b.clip_strike_xz.z);
            if (slen > 0.30f) {
                dir_x = b.clip_strike_xz.x / slen;
                dir_z = b.clip_strike_xz.z / slen;
                strike_x = b.clip_strike_xz.x;
                strike_z = b.clip_strike_xz.z;
                stand_dist = std::max(0.85f, model_radius_ * 2.00f);
            }
        }

        // Fixed defender / impact position (受击位置) directly ahead of the character's lunge line.
        float ex = base_center_.x + strike_x + dir_x * stand_dist;
        float ez = base_center_.z + strike_z + dir_z * stand_dist;

        // If the character rises high in the air, lift and back up gently along the front axis so full body stays framed.
        const float elev = std::max(0.f, follow_offset_.y);
        float ey = base_center_.y - model_radius_ * 0.14f;
        if (elev > 0.30f) {
            ey += (elev - 0.30f) * 0.80f;
            const float extra_back = std::min(model_radius_ * 1.45f, (elev - 0.30f) * 0.55f);
            ex += dir_x * extra_back;
            ez += dir_z * extra_back;
        }

        // Real-time near-plane cushion strictly along the attack axis (never sideways!) if a frame overshoots strike apex.
        const float min_gap = std::max(0.78f, model_radius_ * 1.60f);
        const float live_x = base_center_.x + follow_offset_.x;
        const float live_z = base_center_.z + follow_offset_.z;
        const float along = (ex - live_x) * dir_x + (ez - live_z) * dir_z;
        if (along < min_gap) {
            const float push = min_gap - along;
            ex += dir_x * push;
            ez += dir_z * push;
        }
        return {ex, ey, ez};
    }

    static void init_facial_state(GpuBundle& b) {
        const auto& fi = b.main_part.facial_info;
        const bool has_morph = (fi.morph_count > 0 && fi.morph_vert_max > fi.morph_vert_min);
        const bool has_clips = (fi.has_eye_close || fi.has_eye_battle || fi.has_lip_talk || fi.has_surprise);
        b.has_facial = b.is_rigged_actor && (has_morph || has_clips);
        b.facial = FacialState{};
        uint32_t h = 2166136261u;
        for (char c : b.key) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
        b.facial.rng = h ? h : 0x9E3779B9u;
        b.facial.blink_timer = 1.6f + b.facial.next_rand01() * 2.4f;
        b.facial.gaze_timer = 1.2f + b.facial.next_rand01() * 2.0f;
        b.facial.lip_time = fi.lip_talk_peak_sec;
        if (fi.morph_count > 0) {
            b.facial.cur_morphs.assign(fi.morph_count, 0.f);
            b.facial.prev_applied_morphs.assign(fi.morph_count, 0.f);
        }
    }

    void advance_facial_state_locked(GpuBundle& b, float dt, bool& out_changed) {
        out_changed = false;
        if (!b.has_facial || !b.main_part.asset) return;
        auto& fs = b.facial;
        const auto& fi = b.main_part.facial_info;
        const auto& ids = b.main_part.facial_ids;
        const uint32_t mc = fi.morph_count;
        if (mc > 0 && fs.cur_morphs.size() != mc) {
            fs.cur_morphs.assign(mc, 0.f);
            fs.prev_applied_morphs.assign(mc, 0.f);
        }

        const bool playing = b.anim_playing;
        const bool alive = playing || voice_speaking_;
        if (fs.transition_rem > 0.f) {
            fs.transition_rem = std::max(0.f, fs.transition_rem - dt);
        }
        // Smooth live voice RMS envelope (snappy attack, organic release) for natural speech lip-sync.
        if (voice_speaking_) {
            const float rate = (voice_env_ > voice_env_smooth_) ? 30.f : 15.f;
            const float kv = 1.f - std::exp(-rate * std::max(dt, 0.004f));
            voice_env_smooth_ += (voice_env_ - voice_env_smooth_) * kv;
            voice_phase_ = std::fmod(voice_phase_ + dt * (10.5f + 5.5f * voice_env_smooth_), 2.0f * kPi);
        } else if (voice_env_smooth_ > 0.f) {
            const float kv = 1.f - std::exp(-18.f * std::max(dt, 0.004f));
            voice_env_smooth_ *= (1.f - kv);
            if (voice_env_smooth_ < 1e-3f) voice_env_smooth_ = 0.f;
        }

        // 1) Check embedded morph tracks on the currently playing body clip (e.g. damage/down/knockback/dead/rise).
        std::vector<float> clip_morphs(mc, 0.f);
        uint8_t has_clip_morphs = 0;
        if (mc > 0 && fs.last_raw_clip >= 0) {
            ontos_eval_clip_morphs(b.main_part.asset, fs.last_raw_clip, fs.last_local_time,
                                   clip_morphs.data(), mc, &has_clip_morphs);
        }

        // 2) Natural blink cadence (only advances while playing; suppressed when eyes are already shut).
        const bool suppress_blink =
            (expression_mode_ == ExpressionMode::Closed) ||
            (expression_mode_ == ExpressionMode::Wince) ||
            (expression_mode_ == ExpressionMode::Auto && has_clip_morphs != 0 &&
             ((ids.mabu_close_l >= 0 && clip_morphs[static_cast<size_t>(ids.mabu_close_l)] > 0.35f) ||
              (ids.mabu_mabusi >= 0 && clip_morphs[static_cast<size_t>(ids.mabu_mabusi)] > 0.45f)));

        float blink_w = 0.f;
        if (alive) {
            fs.breathe_phase = std::fmod(fs.breathe_phase + dt * 1.45f, 2.0f * kPi);
            if (suppress_blink) {
                fs.blink_phase = -1.f;
                fs.blink_timer = std::max(fs.blink_timer, 0.8f);
            } else if (fs.blink_phase >= 0.f) {
                fs.blink_phase += dt;
                constexpr float kClose = 0.065f;
                constexpr float kHold  = 0.032f;
                constexpr float kOpen  = 0.115f;
                constexpr float kTotal = kClose + kHold + kOpen;
                if (fs.blink_phase < kClose) {
                    const float u = fs.blink_phase / kClose;
                    blink_w = u * u;
                } else if (fs.blink_phase < kClose + kHold) {
                    blink_w = 1.f;
                } else if (fs.blink_phase < kTotal) {
                    const float u = (fs.blink_phase - kClose - kHold) / kOpen;
                    blink_w = 1.f - smoothstep01(u);
                } else {
                    fs.blink_phase = -1.f;
                    if (fs.blink_double) {
                        fs.blink_double = false;
                        fs.blink_timer = 0.19f + fs.next_rand01() * 0.07f;
                    } else {
                        const bool combat_cat = (b.active_cat >= 1 && b.active_cat <= 3);
                        fs.blink_timer = (combat_cat ? 3.5f : 2.6f) + fs.next_rand01() * 2.7f;
                        fs.blink_double = (!combat_cat && fs.next_rand01() < 0.18f);
                    }
                }
            } else {
                fs.blink_timer -= dt;
                if (fs.blink_timer <= 0.f) {
                    fs.blink_phase = 0.f;
                }
            }

            // Subtle living eye gaze micro-saccades (FC_eye_L/R)
            if (suppress_blink || expression_mode_ == ExpressionMode::Closed) {
                fs.gaze_goal_yaw = 0.f;
                fs.gaze_goal_pitch = 0.f;
            } else {
                fs.gaze_timer -= dt;
                if (fs.gaze_timer <= 0.f) {
                    fs.gaze_timer = (voice_speaking_ ? 1.8f : 2.2f) + fs.next_rand01() * 2.4f;
                    if (fs.next_rand01() < (voice_speaking_ ? 0.72f : 0.58f)) {
                        fs.gaze_goal_yaw = 0.f;
                        fs.gaze_goal_pitch = 0.f;
                    } else {
                        const float spread = voice_speaking_ ? 0.55f : 1.0f;
                        fs.gaze_goal_yaw = (fs.next_rand01() * 2.f - 1.f) * 0.036f * spread;   // +/- 2.0 deg
                        fs.gaze_goal_pitch = (fs.next_rand01() * 2.f - 1.f) * 0.017f * spread; // +/- 1.0 deg
                    }
                }
            }
            const float kg = 1.f - std::exp(-14.f * dt);
            fs.gaze_yaw += (fs.gaze_goal_yaw - fs.gaze_yaw) * kg;
            fs.gaze_pitch += (fs.gaze_goal_pitch - fs.gaze_pitch) * kg;
        }

        // 3) Compute target morph weights + official FC_* overlay weights for active mood.
        std::vector<float> goal_m(mc, 0.f);
        auto add_m = [&](int32_t idx, float val) {
            if (idx >= 0 && static_cast<uint32_t>(idx) < mc) {
                goal_m[static_cast<size_t>(idx)] = std::clamp(goal_m[static_cast<size_t>(idx)] + val, -0.5f, 1.15f);
            }
        };
        auto add_pair = [&](int32_t l, int32_t r, float val) {
            add_m(l, val);
            add_m(r, val);
        };

        float goal_close = 0.f;
        float goal_battle = 0.f;
        float goal_lip = 0.f;
        float goal_surprise = 0.f;
        float goal_bone_smile = 0.f;
        float target_lip_time = fi.lip_talk_peak_sec;

        const bool has_rich = (mc >= 16);
        const float breathe = 0.5f + 0.5f * std::sin(fs.breathe_phase);

        auto apply_battle_morphs = [&](float strength) {
            if (fi.has_eye_battle && mc > 0) {
                ontos_overlay_facial_clip(b.main_part.asset, ONTOS_FACIAL_EYE_BATTLE, -1.f, strength,
                                          goal_m.data(), mc, nullptr, nullptr, 0);
            } else if (has_rich) {
                add_m(ids.mabu_nirami, 0.52f * strength);
                add_pair(ids.mayu_angry_l, ids.mayu_angry_r, 0.62f * strength);
                add_pair(ids.mayu_in_l, ids.mayu_in_r, 0.25f * strength);
            }
            if (!has_rich) goal_battle = std::max(goal_battle, strength);
        };

        auto apply_smile_mood = [&](float strength) {
            if (has_rich) {
                // Keep manual Smile gentle and closed-mouth: omit mouth_smileb (wide open grin on Rex/Zeke).
                add_m(ids.mouth_smile, 0.34f * strength);
                add_pair(ids.mayu_joy_l, ids.mayu_joy_r, 0.22f * strength);
                add_m(ids.mabu_smile, 0.16f * strength);
            } else {
                goal_bone_smile = std::max(goal_bone_smile, strength);
            }
        };

        auto apply_shout_mood = [&](float battle_w, float mouth_w) {
            apply_battle_morphs(battle_w);
            if (has_rich) {
                add_m(ids.mouth_shout, 0.85f * mouth_w);
                if (ids.ex_mouth_shouta >= 0 && ids.ex_mouth_shouta != ids.mouth_shout) {
                    add_m(ids.ex_mouth_shouta, 0.35f * mouth_w);
                }
                if (ids.mouth_shout < 0) add_m(ids.mouth_open, 0.80f * mouth_w);
            } else if (fi.has_lip_talk) {
                goal_lip = std::max(goal_lip, mouth_w);
                target_lip_time = fi.lip_talk_peak_sec;
            }
        };

        auto apply_wince_mood = [&](float strength) {
            if (has_rich) {
                add_m(ids.mabu_mabusi, 0.85f * strength);
                add_pair(ids.mabu_close_l, ids.mabu_close_r, 0.36f * strength);
                add_pair(ids.mayu_angryb_l, ids.mayu_angryb_r, 0.55f * strength);
                add_pair(ids.mayu_fear_l, ids.mayu_fear_r, 0.45f * strength);
                add_pair(ids.mouth_oko_l, ids.mouth_oko_r, 0.65f * strength);
                add_m(ids.mouth_shock, 0.28f * strength);
            } else {
                goal_battle = std::max(goal_battle, 0.85f * strength);
                goal_close = std::max(goal_close, 0.52f * strength);
            }
        };

        auto apply_surprise_mood = [&](float strength) {
            if (fi.has_surprise && mc > 0) {
                ontos_overlay_facial_clip(b.main_part.asset, ONTOS_FACIAL_EYE_SURPRISE, -1.f, strength,
                                          goal_m.data(), mc, nullptr, nullptr, 0);
                ontos_overlay_facial_clip(b.main_part.asset, ONTOS_FACIAL_BROW_SURPRISE, -1.f, strength,
                                          goal_m.data(), mc, nullptr, nullptr, 0);
                add_m(ids.mouth_o, 0.65f * strength);
            } else if (has_rich) {
                add_m(ids.mabu_over, 0.88f * strength);
                add_pair(ids.mayu_hi_l, ids.mayu_hi_r, 0.78f * strength);
                add_m(ids.mouth_o, 0.62f * strength);
                if (ids.mouth_o < 0) add_m(ids.mouth_open, 0.55f * strength);
            } else {
                if (fi.has_surprise) goal_surprise = std::max(goal_surprise, strength);
                if (fi.has_lip_talk) {
                    goal_lip = std::max(goal_lip, 0.48f * strength);
                    target_lip_time = fi.lip_talk_peak_sec;
                }
            }
        };

        switch (expression_mode_) {
        case ExpressionMode::Auto: {
            if (has_clip_morphs != 0) {
                // Honor official hand-authored clip morph tracks (damage / knockback / down / dead / rise) at 100%!
                goal_m = clip_morphs;
            } else if (voice_speaking_ && voice_mood_ != VoiceMood::None) {
                // Voice-driven adaptive mood while speaking in Auto mode.
                if (voice_mood_ == VoiceMood::Warm) {
                    const float smile_w = (0.72f + 0.06f * breathe) * (1.f - 0.30f * voice_env_smooth_);
                    apply_smile_mood(smile_w);
                } else if (voice_mood_ == VoiceMood::Fierce) {
                    apply_battle_morphs(0.78f);
                } else if (voice_mood_ == VoiceMood::Shout) {
                    apply_battle_morphs(0.96f);
                } else if (voice_mood_ == VoiceMood::Wince) {
                    apply_wince_mood(0.58f);
                }
            } else if (b.active_cat == static_cast<int8_t>(AnimCategory::Idle)) {
                // Official neutral default facial pose during Idle (closed mouth — avoids open-mouth grin on Rex/Zeke),
                // while keeping natural blinking and subtle FC_eye_L/R gaze micro-saccades active below.
            } else if (b.active_cat == static_cast<int8_t>(AnimCategory::BattleIdle)) {
                apply_battle_morphs(0.88f);
                if (has_rich) add_pair(ids.mouth_oko_l, ids.mouth_oko_r, 0.18f);
            } else if (b.active_cat == static_cast<int8_t>(AnimCategory::Art) ||
                       b.active_cat == static_cast<int8_t>(AnimCategory::Special)) {
                const bool is_sp = (b.active_cat == static_cast<int8_t>(AnimCategory::Special));
                float dur = 0.f;
                if (b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size()) {
                    dur = b.entries[static_cast<size_t>(b.active_entry)].total_duration;
                }
                const float u = (dur > 0.05f) ? std::clamp(b.clip_time / dur, 0.f, 1.f) : 0.5f;
                const float env = std::sin(kPi * std::clamp((u - 0.12f) / 0.66f, 0.f, 1.f));
                apply_shout_mood(1.0f, env * (is_sp ? 0.92f : 0.68f));
            } else if (b.active_cat == static_cast<int8_t>(AnimCategory::Hit)) {
                apply_wince_mood(0.95f);
            }
            break;
        }
        case ExpressionMode::Smile:
            apply_smile_mood(1.05f + 0.06f * breathe);
            break;
        case ExpressionMode::Fierce:
            apply_battle_morphs(1.0f);
            if (has_rich) add_pair(ids.mouth_oko_l, ids.mouth_oko_r, 0.25f);
            break;
        case ExpressionMode::Shout:
            apply_shout_mood(1.0f, 0.95f + 0.05f * breathe);
            break;
        case ExpressionMode::Wince:
            apply_wince_mood(1.0f);
            break;
        case ExpressionMode::Surprise:
            apply_surprise_mood(1.0f);
            break;
        case ExpressionMode::Closed:
            if (fi.has_eye_close && mc > 0) {
                ontos_overlay_facial_clip(b.main_part.asset, ONTOS_FACIAL_EYE_CLOSE, -1.f, 1.0f,
                                          goal_m.data(), mc, nullptr, nullptr, 0);
            } else if (has_rich) {
                add_pair(ids.mabu_close_l, ids.mabu_close_r, 1.0f);
            } else {
                goal_close = 1.0f;
            }
            apply_smile_mood(0.45f);
            break;
        case ExpressionMode::Neutral:
        default:
            break;
        }

        // Layer natural blink smoothly on top (works on both morph-driven and FC_libA bone-driven characters).
        if (blink_w > 1e-3f) {
            if (fi.has_eye_close && mc > 0) {
                std::vector<float> blink_m(mc, 0.f);
                ontos_overlay_facial_clip(b.main_part.asset, ONTOS_FACIAL_EYE_CLOSE, -1.f, blink_w,
                                          blink_m.data(), mc, nullptr, nullptr, 0);
                for (uint32_t i = 0; i < mc; ++i) {
                    if (blink_m[i] > goal_m[i]) goal_m[i] = blink_m[i];
                }
            } else if (has_rich) {
                if (ids.mabu_close_l >= 0) {
                    auto& dst = goal_m[static_cast<size_t>(ids.mabu_close_l)];
                    dst = std::max(dst, blink_w);
                }
                if (ids.mabu_close_r >= 0) {
                    auto& dst = goal_m[static_cast<size_t>(ids.mabu_close_r)];
                    dst = std::max(dst, blink_w);
                }
            } else {
                goal_close = std::max(goal_close, blink_w);
            }
        }

        // Real-time RMS voice lip-sync overlay (works seamlessly on both Morph Target and FC_* bone-only characters).
        const bool lip_active = voice_speaking_ || voice_env_smooth_ > 1e-3f;
        if (lip_active && voice_env_smooth_ > 1e-3f) {
            const float amp = std::clamp(voice_env_smooth_, 0.f, 1.f);
            const float syl = 0.5f + 0.5f * std::sin(voice_phase_);
            if (has_rich) {
                // Relax static closed-mouth frown while speaking so jaw/lip morphs stay natural.
                if (ids.mouth_oko_l >= 0) goal_m[static_cast<size_t>(ids.mouth_oko_l)] *= (1.f - 0.85f * amp);
                if (ids.mouth_oko_r >= 0) goal_m[static_cast<size_t>(ids.mouth_oko_r)] *= (1.f - 0.85f * amp);
                if (ids.mouth_talk >= 0) {
                    add_m(ids.mouth_talk, amp * (0.66f + 0.28f * syl));
                } else if (ids.mouth_open >= 0) {
                    add_m(ids.mouth_open, amp * (0.64f + 0.26f * syl));
                }
                if (ids.mouth_open >= 0 && ids.mouth_open != ids.mouth_talk) {
                    add_m(ids.mouth_open, amp * (0.22f + 0.16f * syl));
                }
                if (ids.mouth_o >= 0) {
                    add_m(ids.mouth_o, amp * 0.26f * (1.f - syl));
                }
                if (voice_mood_ == VoiceMood::Shout && amp > 0.45f) {
                    add_m(ids.mouth_shout, (amp - 0.45f) * 1.15f);
                }
            } else if (fi.has_lip_talk) {
                goal_lip = std::max(goal_lip, std::clamp(amp * 1.15f, 0.f, 1.0f));
                const float ldur = fi.lip_talk_duration;
                if (ldur > 0.08f) {
                    const float u = 0.15f + 0.70f * (0.5f + 0.5f * std::sin(voice_phase_ * 0.65f));
                    target_lip_time = ldur * u;
                } else {
                    target_lip_time = fi.lip_talk_peak_sec;
                }
            }
        }

        // Smooth interpolation (~0.14 s for mood shifts; snappy for fast blink close and voice lip-sync).
        const float k_mood = (!fs.morphs_initialized) ? 1.f : (1.f - std::exp(-16.f * std::max(dt, 0.008f)));
        const float k_fast = (!fs.morphs_initialized || blink_w > 0.05f) ? 1.f : k_mood;
        const float k_lip  = (!fs.morphs_initialized) ? 1.f : (1.f - std::exp(-34.f * std::max(dt, 0.008f)));

        auto blend_scalar = [&](float& cur, float goal, float k) {
            const float next = cur + (goal - cur) * k;
            if (std::fabs(next - cur) > 1e-4f) out_changed = true;
            cur = (std::fabs(goal - next) < 5e-4f) ? goal : next;
        };
        blend_scalar(fs.w_close, goal_close, k_fast);
        blend_scalar(fs.w_battle, goal_battle, k_mood);
        blend_scalar(fs.w_lip, goal_lip, lip_active ? k_lip : k_mood);
        blend_scalar(fs.w_surprise, goal_surprise, k_mood);
        blend_scalar(fs.bone_smile, goal_bone_smile, k_mood);
        if (lip_active && std::fabs(target_lip_time - fs.lip_time) > 1e-3f) out_changed = true;
        fs.lip_time = target_lip_time;

        for (uint32_t i = 0; i < mc; ++i) {
            const int32_t ii = static_cast<int32_t>(i);
            const bool is_lid = (ii == ids.mabu_close_l || ii == ids.mabu_close_r);
            const bool is_lip_m = lip_active && (ii == ids.mouth_talk || ii == ids.mouth_open ||
                                                 ii == ids.mouth_o || ii == ids.mouth_shout);
            const float k = is_lid ? k_fast : (is_lip_m ? k_lip : k_mood);
            const float next = fs.cur_morphs[i] + (goal_m[i] - fs.cur_morphs[i]) * k;
            if (std::fabs(next - fs.cur_morphs[i]) > 2e-4f) out_changed = true;
            fs.cur_morphs[i] = (std::fabs(goal_m[i] - next) < 5e-4f) ? goal_m[i] : next;
        }
        if (!fs.morphs_initialized) {
            fs.morphs_initialized = true;
            out_changed = true;
        }
        if (alive && (std::fabs(fs.gaze_yaw - fs.gaze_goal_yaw) > 1e-4f ||
                      std::fabs(fs.gaze_pitch - fs.gaze_goal_pitch) > 1e-4f)) {
            out_changed = true;
        }
    }

    void apply_facial_to_bundle_locked(GpuBundle& b) {
        if (!b.has_facial || !b.main_part.asset) return;
        auto& mp = b.main_part;
        auto& fs = b.facial;
        const auto& fi = mp.facial_info;
        const auto& ids = mp.facial_ids;
        const uint32_t nb = mp.bone_count;

        // 1) Restore clean post-crossfade body pose before overlaying FC_* facial bones (prevents drift when paused!).
        if (nb > 0 && mp.base_body_model_mats.size() >= static_cast<size_t>(nb) * 16u &&
            mp.base_body_skin_mats.size() >= static_cast<size_t>(nb) * 16u) {
            mp.cur_model_mats = mp.base_body_model_mats;
            mp.cur_skin_mats = mp.base_body_skin_mats;
            bool bones_modified = false;

            if (fs.w_battle > 1e-3f && fi.has_eye_battle) {
                ontos_overlay_facial_clip(mp.asset, ONTOS_FACIAL_EYE_BATTLE, -1.f, fs.w_battle,
                                          nullptr, 0, mp.cur_model_mats.data(), mp.cur_skin_mats.data(), nb);
                bones_modified = true;
            }
            if (fs.w_surprise > 1e-3f && fi.has_surprise) {
                ontos_overlay_facial_clip(mp.asset, ONTOS_FACIAL_EYE_SURPRISE, -1.f, fs.w_surprise,
                                          nullptr, 0, mp.cur_model_mats.data(), mp.cur_skin_mats.data(), nb);
                ontos_overlay_facial_clip(mp.asset, ONTOS_FACIAL_BROW_SURPRISE, -1.f, fs.w_surprise,
                                          nullptr, 0, mp.cur_model_mats.data(), mp.cur_skin_mats.data(), nb);
                bones_modified = true;
            }
            if (fs.w_lip > 1e-3f && fi.has_lip_talk) {
                ontos_overlay_facial_clip(mp.asset, ONTOS_FACIAL_LIP_TALK, fs.lip_time, fs.w_lip,
                                          nullptr, 0, mp.cur_model_mats.data(), mp.cur_skin_mats.data(), nb);
                bones_modified = true;
            }
            if (fs.w_close > 1e-3f && fi.has_eye_close) {
                ontos_overlay_facial_clip(mp.asset, ONTOS_FACIAL_EYE_CLOSE, -1.f, fs.w_close,
                                          nullptr, 0, mp.cur_model_mats.data(), mp.cur_skin_mats.data(), nb);
                bones_modified = true;
            }

            // Subtle smile lift on bone-only rare blades (FC_dim_L/R corners + gentle FC_bwA lift)
            if (fs.bone_smile > 1e-3f && fi.morph_count < 16) {
                auto shift_bone_local = [&](int32_t bi, Vec3 dt) {
                    if (bi < 0 || static_cast<uint32_t>(bi) >= nb || mp.bone_inv_binds.size() != nb) return;
                    Mat4 cur{};
                    std::memcpy(cur.data(), mp.cur_model_mats.data() + static_cast<size_t>(bi) * 16u, 64);
                    Mat4 dm = mat4_identity();
                    dm[12] = dt.x; dm[13] = dt.y; dm[14] = dt.z;
                    const Mat4 nm = mat4_mul(cur, dm);
                    const Mat4 sk = mat4_mul(nm, mp.bone_inv_binds[static_cast<size_t>(bi)]);
                    std::memcpy(mp.cur_model_mats.data() + static_cast<size_t>(bi) * 16u, nm.data(), 64);
                    std::memcpy(mp.cur_skin_mats.data() + static_cast<size_t>(bi) * 16u, sk.data(), 64);
                    bones_modified = true;
                };
                shift_bone_local(ids.fc_dim_l, {0.f, 0.0028f * fs.bone_smile, 0.f});
                shift_bone_local(ids.fc_dim_r, {0.f, 0.0028f * fs.bone_smile, 0.f});
                shift_bone_local(ids.fc_bwa_l, {0.f, 0.0018f * fs.bone_smile, 0.f});
                shift_bone_local(ids.fc_bwa_r, {0.f, 0.0018f * fs.bone_smile, 0.f});
            }

            // Subtle living eye gaze micro-saccade on FC_eye_L / FC_eye_R
            if ((std::fabs(fs.gaze_yaw) > 1e-4f || std::fabs(fs.gaze_pitch) > 1e-4f) &&
                mp.bone_inv_binds.size() == nb) {
                const float hy = fs.gaze_yaw * 0.5f;
                const float hp = fs.gaze_pitch * 0.5f;
                const Quat qy{0.f, std::sin(hy), 0.f, std::cos(hy)};
                const Quat qz{0.f, 0.f, std::sin(hp), std::cos(hp)};
                const Quat qg = quat_norm({
                    qy.w * qz.x + qy.x * qz.w + qy.y * qz.z - qy.z * qz.y,
                    qy.w * qz.y - qy.x * qz.z + qy.y * qz.w + qy.z * qz.x,
                    qy.w * qz.z + qy.x * qz.y - qy.y * qz.x + qy.z * qz.w,
                    qy.w * qz.w - qy.x * qz.x - qy.y * qz.y - qy.z * qz.z,
                });
                const Mat4 rot_m = trs_to_mat4({{}, qg, {1.f, 1.f, 1.f}});
                for (int32_t ebi : {ids.fc_eye_l, ids.fc_eye_r}) {
                    if (ebi < 0 || static_cast<uint32_t>(ebi) >= nb) continue;
                    Mat4 cur{};
                    std::memcpy(cur.data(), mp.cur_model_mats.data() + static_cast<size_t>(ebi) * 16u, 64);
                    const Mat4 nm = mat4_mul(cur, rot_m);
                    const Mat4 sk = mat4_mul(nm, mp.bone_inv_binds[static_cast<size_t>(ebi)]);
                    std::memcpy(mp.cur_model_mats.data() + static_cast<size_t>(ebi) * 16u, nm.data(), 64);
                    std::memcpy(mp.cur_skin_mats.data() + static_cast<size_t>(ebi) * 16u, sk.data(), 64);
                    bones_modified = true;
                }
            }

            if (bones_modified) {
                mp.slot_bones_dirty = {true, true, true};
            }
        }

        // 2) Apply sparse vertex morph targets strictly onto [morph_vert_min .. morph_vert_max] when weights changed.
        if (mp.vbo_stride > 0 && !mp.morphed_verts.empty() && !fs.cur_morphs.empty()) {
            bool weights_changed = (fs.prev_applied_morphs.size() != fs.cur_morphs.size());
            if (!weights_changed) {
                for (size_t i = 0; i < fs.cur_morphs.size(); ++i) {
                    if (std::fabs(fs.cur_morphs[i] - fs.prev_applied_morphs[i]) > 2e-4f) {
                        weights_changed = true;
                        break;
                    }
                }
            }
            if (weights_changed) {
                ontos_apply_morphs(mp.asset, fs.cur_morphs.data(), static_cast<uint32_t>(fs.cur_morphs.size()),
                                   mp.morphed_verts.data(), fi.morph_vert_min,
                                   static_cast<uint32_t>(mp.morphed_verts.size()));
                fs.prev_applied_morphs = fs.cur_morphs;
                mp.slot_morphs_dirty = {true, true, true};
            }
        }
    }

    void eval_bundle_pose_locked(GpuBundle& b) {
        if (!b.main_part.asset || !b.main_part.bone_count) return;
        const uint32_t nb = b.main_part.bone_count;
        if (b.main_part.cur_skin_mats.size() < static_cast<size_t>(nb) * 16u)
            b.main_part.cur_skin_mats.resize(static_cast<size_t>(nb) * 16u);
        if (b.main_part.cur_model_mats.size() < static_cast<size_t>(nb) * 16u)
            b.main_part.cur_model_mats.resize(static_cast<size_t>(nb) * 16u);

        int32_t raw_clip = -1;
        float local_time = b.clip_time;
        b.active_stage = 0;
        if (b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size()) {
            const auto& ae = b.entries[static_cast<size_t>(b.active_entry)];
            float acc = 0.f;
            for (size_t si = 0; si < ae.segments.size(); ++si) {
                const float sd = ae.seg_durations[si];
                if (b.clip_time <= acc + sd || si + 1 == ae.segments.size()) {
                    raw_clip = ae.segments[si];
                    local_time = std::clamp(b.clip_time - acc, 0.f, sd);
                    b.active_stage = static_cast<uint8_t>(si);
                    break;
                }
                acc += sd;
            }
        }

        if (ontos_eval_pose(b.main_part.asset, raw_clip, local_time,
                            b.main_part.cur_skin_mats.data(), b.main_part.cur_model_mats.data(),
                            nb) == ONTOS_OK) {
            if (b.blend_active() && b.blend_from_local.size() == nb &&
                b.main_part.bone_inv_binds.size() == nb && b.main_part.bone_topo.size() == nb) {
                const float w = smoothstep01(b.blend_elapsed / b.blend_duration);
                std::vector<Trs> target_local;
                extract_local_trs(b.main_part, target_local);
                std::vector<Mat4> blended_models(nb, mat4_identity());
                for (uint32_t bi : b.main_part.bone_topo) {
                    const Mat4 loc = trs_to_mat4(trs_blend(b.blend_from_local[bi], target_local[bi], w));
                    const int32_t par = (bi < b.main_part.bone_parents.size()) ? b.main_part.bone_parents[bi] : -1;
                    blended_models[bi] = (par >= 0 && static_cast<uint32_t>(par) < nb)
                                             ? mat4_mul(blended_models[static_cast<uint32_t>(par)], loc)
                                             : loc;
                }
                for (uint32_t bi = 0; bi < nb; ++bi) {
                    const Mat4 sk = mat4_mul(blended_models[bi], b.main_part.bone_inv_binds[bi]);
                    std::memcpy(b.main_part.cur_model_mats.data() + static_cast<size_t>(bi) * 16u,
                                blended_models[bi].data(), 64);
                    std::memcpy(b.main_part.cur_skin_mats.data() + static_cast<size_t>(bi) * 16u,
                                sk.data(), 64);
                }
            }
            b.facial.last_raw_clip = raw_clip;
            b.facial.last_local_time = local_time;
            b.main_part.vis_mask = ontos_eval_visibility(b.main_part.asset, raw_clip, local_time);
            b.main_part.base_body_model_mats = b.main_part.cur_model_mats;
            b.main_part.base_body_skin_mats = b.main_part.cur_skin_mats;
            if (b.has_facial) {
                apply_facial_to_bundle_locked(b);
            }
            b.main_part.slot_bones_dirty = {true, true, true};
            update_live_track_delta_locked(b);
            for (auto& att : b.attaches) {
                if (!att.active || att.fixed_xform || att.bone_idx < 0 ||
                    static_cast<size_t>(att.bone_idx + 1) * 16u > b.main_part.cur_model_mats.size())
                    continue;
                if (att.use_sheath_fallback) {
                    att.hidden_pose = false;
                    att.xform = compute_sheath_fallback_xform(
                        b.main_part.cur_model_mats, att.bone_idx, att.sheath_head_idx, att.mirror_sheath);
                } else {
                    const float* wm = b.main_part.cur_model_mats.data() + static_cast<size_t>(att.bone_idx) * 16u;
                    std::memcpy(att.xform.data(), wm, 64);
                    // Systemic guard: hide weapon during Blade toss-away frames where EX_wp_R/L shoots off-screen.
                    bool tossed = false;
                    if (att.ref_spine_idx >= 0 &&
                        static_cast<size_t>(att.ref_spine_idx + 1) * 16u <= b.main_part.cur_model_mats.size()) {
                        const float* sp = b.main_part.cur_model_mats.data() + static_cast<size_t>(att.ref_spine_idx) * 16u;
                        const Vec3 d{wm[12] - sp[12], wm[13] - sp[13], wm[14] - sp[14]};
                        tossed = (dot3(d, d) > 2.2f * 2.2f);
                    }
                    att.hidden_pose = tossed;
                }
            }
        }
        for (auto& att : b.attaches) {
            if (!att.active || !att.part.asset || att.part.bone_count == 0)
                continue;
            AttachClipMatch m{att.part.initial_clip, att.duration, true};
            if (raw_clip >= 0 && static_cast<size_t>(raw_clip) < att.clip_map.size()) {
                m = att.clip_map[static_cast<size_t>(raw_clip)];
            }
            if (m.clip_idx < 0)
                continue;
            const uint32_t anb = att.part.bone_count;
            if (att.part.cur_skin_mats.size() < static_cast<size_t>(anb) * 16u)
                att.part.cur_skin_mats.resize(static_cast<size_t>(anb) * 16u);
            const float at = (m.duration <= 0.001f)
                                 ? 0.f
                                 : (m.loop ? std::fmod(b.clip_time, m.duration)
                                           : std::clamp(local_time, 0.f, m.duration));
            if (ontos_eval_pose(att.part.asset, m.clip_idx, at,
                                att.part.cur_skin_mats.data(), nullptr, anb) == ONTOS_OK) {
                att.part.vis_mask = ontos_eval_visibility(att.part.asset, m.clip_idx, at);
                att.part.slot_bones_dirty = {true, true, true};
            }
        }
        dirty_.store(true, std::memory_order_release);
    }

    void reset_follow_spring_locked() {
        follow_offset_ = {};
        follow_vel_ = {};
        follow_dist_boost_ = 0.f;
        follow_boost_vel_ = 0.f;
    }

    void refresh_model_metrics_locked(const GpuBundle& b) {
        const Vec3 size = b.bounds_max - b.bounds_min;
        const float radius = std::max(0.25f, 0.5f * std::sqrt(dot3(size, size)));
        const Vec3 center = (b.bounds_min + b.bounds_max) * 0.5f;
        model_radius_ = radius;
        base_center_ = {center.x, b.bounds_min.y + size.y * 0.50f, center.z};
        if (b.hover_on_stage) {
            // Frame both the levitating weapon and the Aether pedestal disc cleanly in view.
            base_center_.y -= b.hover_drop * 0.22f;
        }
        cam_min_dist_ = std::max(0.18f, radius * 0.28f);
        cam_max_dist_ = std::max(4.0f, radius * 6.0f);
    }

    void apply_default_camera_locked(const GpuBundle& b, CameraPreset preset, bool snap) {
        preset_ = preset;
        resonance_active_ = false;
        resonance_orbit_ = false;
        confront_anchored_ = false;
        refresh_model_metrics_locked(b);

        if (preset == CameraPreset::Head && b.has_head) {
            goal_target_ = b.head_pos;
            goal_yaw_ = 0.22f;
            goal_pitch_ = 0.06f;
            goal_dist_ = std::clamp(model_radius_ * 0.78f, 0.40f, model_radius_ * 1.38f);
        } else {
            const Vec3 size = b.bounds_max - b.bounds_min;
            // Perspective vertical FOV is 38 deg (half = 19 deg). Fit full head-to-toe height and horizontal span
            // with ~14% breathing room so tall Drivers and wide/winged Blades are never clipped at head or feet.
            const float half_fov_tan = std::tan(19.0f * kPi / 180.0f);
            const float dist_for_h = (size.y * 0.58f) / half_fov_tan;
            const float horiz_span = std::max(size.x, size.z);
            const float dist_for_w = (horiz_span * 0.58f) / (half_fov_tan * std::max(0.55f, viewport_aspect_));
            goal_target_ = base_center_;
            goal_yaw_ = -0.35f;
            goal_pitch_ = b.hover_on_stage ? 0.18f : 0.11f;
            goal_dist_ = std::max({0.75f, model_radius_ * (b.hover_on_stage ? 2.55f : 2.52f), dist_for_h, dist_for_w});
        }

        if (snap) {
            cam_target_ = goal_target_;
            cam_yaw_ = goal_yaw_;
            cam_pitch_ = goal_pitch_;
            cam_dist_ = goal_dist_;
            cam_moving_ = false;
        } else {
            cam_moving_ = true;
        }
    }

    void start_resonance_sweep_locked(const GpuBundle& b) {
        refresh_model_metrics_locked(b);
        resonance_active_ = true;
        resonance_orbit_ = false;
        resonance_t_ = 0.f;
        res_start_target_ = b.has_head
            ? (b.head_pos * 0.72f + base_center_ * 0.28f)
            : (base_center_ + Vec3{0.f, model_radius_ * 0.30f, 0.f});
        res_start_yaw_ = 0.62f;
        res_start_pitch_ = -0.08f;
        res_start_dist_ = std::clamp(model_radius_ * 0.92f, 0.42f, model_radius_ * 1.28f);

        res_end_target_ = base_center_;
        res_end_yaw_ = -0.36f;
        res_end_pitch_ = b.hover_on_stage ? 0.18f : 0.13f;
        res_end_dist_ = std::max(0.75f, model_radius_ * (b.hover_on_stage ? 2.55f : 2.42f));

        cam_target_ = res_start_target_;
        cam_yaw_ = res_start_yaw_;
        cam_pitch_ = res_start_pitch_;
        cam_dist_ = res_start_dist_;
        goal_target_ = cam_target_;
        goal_yaw_ = cam_yaw_;
        goal_pitch_ = cam_pitch_;
        goal_dist_ = cam_dist_;
        cam_moving_ = false;
    }

    void apply_camera_for_active_mode_locked(const GpuBundle& b, bool snap) {
        if (camera_mode_ == CameraMode::Resonance) {
            confront_anchored_ = false;
            start_resonance_sweep_locked(b);
            return;
        }
        if (camera_mode_ == CameraMode::Confront) {
            const bool was_anchored = confront_anchored_;
            resonance_active_ = false;
            resonance_orbit_ = false;
            refresh_model_metrics_locked(b);
            confront_anchored_ = true;
            const Vec3 goal_eye = compute_confront_eye_goal_locked(b);
            if (snap) {
                confront_eye_ = goal_eye;
                confront_eye_vel_ = {};
            } else if (!was_anchored) {
                // Start smooth transition from current orbit eye into the fixed impact position.
                const float cp = std::cos(cam_pitch_), sp = std::sin(cam_pitch_);
                const float cy = std::cos(cam_yaw_), sy = std::sin(cam_yaw_);
                const Vec3 cur_tgt = cam_target_ + follow_offset_;
                confront_eye_ = {
                    cur_tgt.x + cam_dist_ * cp * sy,
                    cur_tgt.y + cam_dist_ * sp,
                    cur_tgt.z + cam_dist_ * cp * cy,
                };
                confront_eye_vel_ = {};
            }
            cam_target_ = base_center_;
            goal_target_ = base_center_;
            cam_yaw_ = 0.f;
            goal_yaw_ = 0.f;
            cam_pitch_ = -0.07f;
            goal_pitch_ = -0.07f;
            cam_dist_ = std::max(0.75f, model_radius_ * 2.25f);
            goal_dist_ = cam_dist_;
            cam_moving_ = false;
            return;
        }
        confront_anchored_ = false;
        apply_default_camera_locked(b, snap ? CameraPreset::Full : preset_, snap);
    }
};
