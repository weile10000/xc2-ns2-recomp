// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkan resources, model cache and portrait atlas. Lifetime follows the render hook.
struct StudioRenderer {
    // GPU objects (owned on render thread)
    nxrt::gfx::Device* dev_ = nullptr;
    bool gpu_ready_ = false;
    bool rt_in_read_layout_ = false;
    VkSampleCountFlagBits msaa_samples_ = VK_SAMPLE_COUNT_1_BIT;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkSampler shadow_sampler_ = VK_NULL_HANDLE;
    std::array<VkSampler, 9> samplers_{};
    VkDescriptorSetLayout ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout stage_ds_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout stage_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout bg_pipe_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet stage_ds_ = VK_NULL_HANDLE;
    VkShaderModule vs_ = VK_NULL_HANDLE;
    VkShaderModule fs_ = VK_NULL_HANDLE;
    VkShaderModule shadow_vs_ = VK_NULL_HANDLE;
    VkShaderModule shadow_fs_ = VK_NULL_HANDLE;
    VkShaderModule bg_vs_ = VK_NULL_HANDLE;
    VkShaderModule bg_fs_ = VK_NULL_HANDLE;
    VkShaderModule stage_vs_ = VK_NULL_HANDLE;
    VkShaderModule stage_fs_ = VK_NULL_HANDLE;
    VkPipeline pipe_bg_ = VK_NULL_HANDLE;
    VkPipeline pipe_stage_ = VK_NULL_HANDLE;
    VkPipeline pipe_shadow_cull_ = VK_NULL_HANDLE;
    VkPipeline pipe_shadow_nocull_ = VK_NULL_HANDLE;
    VkPipeline pipe_opaque_cull_ = VK_NULL_HANDLE;
    VkPipeline pipe_opaque_nocull_ = VK_NULL_HANDLE;
    VkPipeline pipe_blend_nocull_ = VK_NULL_HANDLE;
    VkPipeline pipe_add_nocull_ = VK_NULL_HANDLE;
    VkPipeline pipe_port_cull_ = VK_NULL_HANDLE;
    VkPipeline pipe_port_nocull_ = VK_NULL_HANDLE;
    nxrt::gfx::Buffer ubo_buf_;
    nxrt::gfx::Image dummy_white_;
    nxrt::gfx::Image dummy_normal_;
    nxrt::gfx::Image dummy_orm_;
    nxrt::gfx::Image dummy_black_;
    nxrt::gfx::Image rt_msaa_color_;
    nxrt::gfx::Image rt_color_;
    nxrt::gfx::Image rt_depth_;
    nxrt::gfx::Image shadow_depth_;
    uint64_t rt_hud_handle_ = 0;

    nxrt::gfx::Image port_color_;
    nxrt::gfx::Image port_depth_;
    nxrt::gfx::Buffer port_readback_;
    nxrt::gfx::Buffer shot_readback_;
    nxrt::gfx::Image portrait_atlas_;
    nxrt::gfx::Buffer portrait_upload_buf_;
    std::atomic<uint64_t> portrait_atlas_handle_{0};
    std::atomic<uint64_t> portrait_frame_{0};

    uint64_t lru_clock_ = 0;
    std::unordered_map<std::string, std::unique_ptr<GpuBundle>> gpu_cache_;

    std::mutex portrait_mu_;
    std::array<PortraitAtlasSlot, kPortraitAtlasSlots> atlas_slots_{};
    std::unordered_map<std::string, PortraitEntry> portraits_;

    bool init_gpu(nxrt::gfx::Device& dev) {
        if (gpu_ready_) return true;
        dev_ = &dev;
        VkDevice d = dev.device();

        // Detect 4x MSAA support on both color and depth targets.
        const auto& limits = dev.properties().limits;
        const VkSampleCountFlags msaa_mask =
            limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        msaa_samples_ = (msaa_mask & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;

        // 3x3 sampler table indexed by (wrap_u * 3 + wrap_v): 0=ClampToEdge, 1=Repeat, 2=MirrorRepeat.
        const VkSamplerAddressMode kModes[3] = {
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        };
        for (int u = 0; u < 3; ++u) {
            for (int v = 0; v < 3; ++v) {
                VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                sci.magFilter = VK_FILTER_LINEAR;
                sci.minFilter = VK_FILTER_LINEAR;
                sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
                sci.addressModeU = kModes[u];
                sci.addressModeV = kModes[v];
                sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                sci.maxAnisotropy = dev.features().sampler_anisotropy ? 4.0f : 1.0f;
                sci.anisotropyEnable = dev.features().sampler_anisotropy ? VK_TRUE : VK_FALSE;
                if (vkCreateSampler(d, &sci, nullptr, &samplers_[u * 3 + v]) != VK_SUCCESS) return false;
            }
        }
        sampler_ = samplers_[1 * 3 + 1];

        // Hardware PCF comparison sampler for the 1024x1024 studio shadow map
        {
            VkSamplerCreateInfo ssci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            ssci.magFilter = VK_FILTER_LINEAR;
            ssci.minFilter = VK_FILTER_LINEAR;
            ssci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            ssci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            ssci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            ssci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            ssci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
            ssci.compareEnable = VK_TRUE;
            ssci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
            if (vkCreateSampler(d, &ssci, nullptr, &shadow_sampler_) != VK_SUCCESS) return false;
        }

        // Mesh descriptor set layout (0=Dynamic UBO, 1=Dynamic Bone SSBO, 2=Albedo, 3=Normal, 4=ORM/SPM, 5=Emissive/GLO, 6=ShadowMap)
        VkDescriptorSetLayoutBinding binds[7] = {};
        binds[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        binds[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        binds[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        binds[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        binds[4] = {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        binds[5] = {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        binds[6] = {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dsl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dsl.bindingCount = 7;
        dsl.pBindings = binds;
        if (vkCreateDescriptorSetLayout(d, &dsl, nullptr, &ds_layout_) != VK_SUCCESS) return false;

        VkPushConstantRange pcr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(StudioPush)};
        VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1;
        pli.pSetLayouts = &ds_layout_;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pcr;
        if (vkCreatePipelineLayout(d, &pli, nullptr, &pipe_layout_) != VK_SUCCESS) return false;

        // Stage descriptor set layout (0=Dynamic UBO) + pipeline layout
        VkDescriptorSetLayoutBinding stage_bind = {
            0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo stage_dsl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        stage_dsl.bindingCount = 1;
        stage_dsl.pBindings = &stage_bind;
        if (vkCreateDescriptorSetLayout(d, &stage_dsl, nullptr, &stage_ds_layout_) != VK_SUCCESS) return false;

        VkPushConstantRange stage_pcr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(StagePush)};
        VkPipelineLayoutCreateInfo stage_pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        stage_pli.setLayoutCount = 1;
        stage_pli.pSetLayouts = &stage_ds_layout_;
        stage_pli.pushConstantRangeCount = 1;
        stage_pli.pPushConstantRanges = &stage_pcr;
        if (vkCreatePipelineLayout(d, &stage_pli, nullptr, &stage_pipe_layout_) != VK_SUCCESS) return false;

        // Backdrop pipeline layout (shares Dynamic StudioUbo for theme_info & parallax)
        VkPipelineLayoutCreateInfo bg_pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        bg_pli.setLayoutCount = 1;
        bg_pli.pSetLayouts = &stage_ds_layout_;
        if (vkCreatePipelineLayout(d, &bg_pli, nullptr, &bg_pipe_layout_) != VK_SUCCESS) return false;

        VkDescriptorPoolSize pool_sizes[3] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1024},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1024},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6144},
        };
        VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        dpi.maxSets = 1024;
        dpi.poolSizeCount = 3;
        dpi.pPoolSizes = pool_sizes;
        if (vkCreateDescriptorPool(d, &dpi, nullptr, &desc_pool_) != VK_SUCCESS) return false;

        // Shader modules
        auto make_mod = [&](const uint32_t* words, size_t bytes) -> VkShaderModule {
            VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            ci.codeSize = bytes;
            ci.pCode = words;
            VkShaderModule m = VK_NULL_HANDLE;
            return vkCreateShaderModule(d, &ci, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
        };
        vs_ = make_mod(kStudioMeshVertSpv, sizeof(kStudioMeshVertSpv));
        fs_ = make_mod(kStudioMeshFragSpv, sizeof(kStudioMeshFragSpv));
        shadow_vs_ = make_mod(kStudioShadowVertSpv, sizeof(kStudioShadowVertSpv));
        shadow_fs_ = make_mod(kStudioShadowFragSpv, sizeof(kStudioShadowFragSpv));
        bg_vs_ = make_mod(kStudioBgVertSpv, sizeof(kStudioBgVertSpv));
        bg_fs_ = make_mod(kStudioBgFragSpv, sizeof(kStudioBgFragSpv));
        stage_vs_ = make_mod(kStudioStageVertSpv, sizeof(kStudioStageVertSpv));
        stage_fs_ = make_mod(kStudioStageFragSpv, sizeof(kStudioStageFragSpv));
        if (!vs_ || !fs_ || !shadow_vs_ || !shadow_fs_ || !bg_vs_ || !bg_fs_ || !stage_vs_ || !stage_fs_) return false;

        auto make_mesh_pipe = [&](VkFormat color_fmt, VkSampleCountFlagBits samples,
                                  VkCullModeFlags cull, uint8_t blend_mode, bool depth_write) -> VkPipeline {
            VkPipelineShaderStageCreateInfo stages[2] = {};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_, "main", nullptr};

            VkVertexInputBindingDescription vbind = {0, sizeof(OntosVertex), VK_VERTEX_INPUT_RATE_VERTEX};
            VkVertexInputAttributeDescription vattrs[5] = {
                {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, pos))},
                {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, normal))},
                {2, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<uint32_t>(offsetof(OntosVertex, uv0))},
                {3, 0, VK_FORMAT_R16G16B16A16_UINT, static_cast<uint32_t>(offsetof(OntosVertex, bone_indices))},
                {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, bone_weights))},
            };
            VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            vi.vertexBindingDescriptionCount = 1;
            vi.pVertexBindingDescriptions = &vbind;
            vi.vertexAttributeDescriptionCount = 5;
            vi.pVertexAttributeDescriptions = vattrs;

            VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            vp.viewportCount = 1;
            vp.scissorCount = 1;

            VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = cull;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            ms.rasterizationSamples = samples;

            VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

            VkPipelineColorBlendAttachmentState cba = {};
            cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            if (blend_mode == 1) {
                cba.blendEnable = VK_TRUE;
                cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                cba.colorBlendOp = VK_BLEND_OP_ADD;
                cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                cba.alphaBlendOp = VK_BLEND_OP_ADD;
            } else if (blend_mode == 2) {
                cba.blendEnable = VK_TRUE;
                cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                cba.colorBlendOp = VK_BLEND_OP_ADD;
                cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                cba.alphaBlendOp = VK_BLEND_OP_ADD;
            }
            VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = 1;
            cb.pAttachments = &cba;

            VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dyn.dynamicStateCount = 2;
            dyn.pDynamicStates = dyn_states;

            VkPipelineRenderingCreateInfo rend = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rend.colorAttachmentCount = 1;
            rend.pColorAttachmentFormats = &color_fmt;
            rend.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

            VkGraphicsPipelineCreateInfo pci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pci.pNext = &rend;
            pci.stageCount = 2;
            pci.pStages = stages;
            pci.pVertexInputState = &vi;
            pci.pInputAssemblyState = &ia;
            pci.pViewportState = &vp;
            pci.pRasterizationState = &rs;
            pci.pMultisampleState = &ms;
            pci.pDepthStencilState = &ds;
            pci.pColorBlendState = &cb;
            pci.pDynamicState = &dyn;
            pci.layout = pipe_layout_;

            VkPipeline p = VK_NULL_HANDLE;
            return vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pci, nullptr, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
        };

        auto make_proc_pipe = [&](VkShaderModule vs, VkShaderModule fs, VkPipelineLayout layout,
                                  bool depth_test, bool alpha_blend) -> VkPipeline {
            VkPipelineShaderStageCreateInfo stages[2] = {};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

            VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            vp.viewportCount = 1;
            vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            ms.rasterizationSamples = msaa_samples_;
            VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
            ds.depthWriteEnable = VK_FALSE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

            VkPipelineColorBlendAttachmentState cba = {};
            cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            if (alpha_blend) {
                cba.blendEnable = VK_TRUE;
                cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                cba.colorBlendOp = VK_BLEND_OP_ADD;
                cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                cba.alphaBlendOp = VK_BLEND_OP_ADD;
            }
            VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = 1;
            cb.pAttachments = &cba;

            VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dyn.dynamicStateCount = 2;
            dyn.pDynamicStates = dyn_states;

            VkFormat color_fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
            VkPipelineRenderingCreateInfo rend = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rend.colorAttachmentCount = 1;
            rend.pColorAttachmentFormats = &color_fmt;
            rend.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

            VkGraphicsPipelineCreateInfo pci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pci.pNext = &rend;
            pci.stageCount = 2;
            pci.pStages = stages;
            pci.pVertexInputState = &vi;
            pci.pInputAssemblyState = &ia;
            pci.pViewportState = &vp;
            pci.pRasterizationState = &rs;
            pci.pMultisampleState = &ms;
            pci.pDepthStencilState = &ds;
            pci.pColorBlendState = &cb;
            pci.pDynamicState = &dyn;
            pci.layout = layout;

            VkPipeline p = VK_NULL_HANDLE;
            return vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pci, nullptr, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
        };

        auto make_shadow_pipe = [&](VkCullModeFlags cull) -> VkPipeline {
            VkPipelineShaderStageCreateInfo stages[2] = {};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, shadow_vs_, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, shadow_fs_, "main", nullptr};

            VkVertexInputBindingDescription vbind = {0, sizeof(OntosVertex), VK_VERTEX_INPUT_RATE_VERTEX};
            VkVertexInputAttributeDescription vattrs[5] = {
                {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, pos))},
                {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, normal))},
                {2, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<uint32_t>(offsetof(OntosVertex, uv0))},
                {3, 0, VK_FORMAT_R16G16B16A16_UINT, static_cast<uint32_t>(offsetof(OntosVertex, bone_indices))},
                {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(OntosVertex, bone_weights))},
            };
            VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            vi.vertexBindingDescriptionCount = 1;
            vi.pVertexBindingDescriptions = &vbind;
            vi.vertexAttributeDescriptionCount = 5;
            vi.pVertexAttributeDescriptions = vattrs;

            VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            vp.viewportCount = 1;
            vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = cull;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.depthBiasEnable = VK_TRUE;
            rs.depthBiasConstantFactor = 1.25f;
            rs.depthBiasSlopeFactor = 1.75f;
            rs.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = VK_TRUE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = 0;
            VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dyn.dynamicStateCount = 2;
            dyn.pDynamicStates = dyn_states;
            VkPipelineRenderingCreateInfo rend = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rend.colorAttachmentCount = 0;
            rend.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

            VkGraphicsPipelineCreateInfo pci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pci.pNext = &rend;
            pci.stageCount = 2;
            pci.pStages = stages;
            pci.pVertexInputState = &vi;
            pci.pInputAssemblyState = &ia;
            pci.pViewportState = &vp;
            pci.pRasterizationState = &rs;
            pci.pMultisampleState = &ms;
            pci.pDepthStencilState = &ds;
            pci.pColorBlendState = &cb;
            pci.pDynamicState = &dyn;
            pci.layout = pipe_layout_;

            VkPipeline p = VK_NULL_HANDLE;
            return vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pci, nullptr, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
        };

        pipe_bg_            = make_proc_pipe(bg_vs_, bg_fs_, bg_pipe_layout_, false, false);
        pipe_stage_         = make_proc_pipe(stage_vs_, stage_fs_, stage_pipe_layout_, true, true);
        pipe_shadow_cull_   = make_shadow_pipe(VK_CULL_MODE_BACK_BIT);
        pipe_shadow_nocull_ = make_shadow_pipe(VK_CULL_MODE_NONE);
        pipe_opaque_cull_   = make_mesh_pipe(VK_FORMAT_R16G16B16A16_SFLOAT, msaa_samples_, VK_CULL_MODE_BACK_BIT, 0, true);
        pipe_opaque_nocull_ = make_mesh_pipe(VK_FORMAT_R16G16B16A16_SFLOAT, msaa_samples_, VK_CULL_MODE_NONE,     0, true);
        pipe_blend_nocull_  = make_mesh_pipe(VK_FORMAT_R16G16B16A16_SFLOAT, msaa_samples_, VK_CULL_MODE_NONE,     1, false);
        pipe_add_nocull_    = make_mesh_pipe(VK_FORMAT_R16G16B16A16_SFLOAT, msaa_samples_, VK_CULL_MODE_NONE,     2, false);
        pipe_port_cull_     = make_mesh_pipe(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_CULL_MODE_BACK_BIT, 0, true);
        pipe_port_nocull_   = make_mesh_pipe(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_CULL_MODE_NONE,     0, true);
        if (!pipe_bg_ || !pipe_stage_ || !pipe_shadow_cull_ || !pipe_shadow_nocull_ ||
            !pipe_opaque_cull_ || !pipe_opaque_nocull_ ||
            !pipe_blend_nocull_ || !pipe_add_nocull_ || !pipe_port_cull_ || !pipe_port_nocull_)
            return false;

        // Per-slot UBO ring (+ 1 dedicated portrait slot)
        if (dev.create_buffer(static_cast<VkDeviceSize>(kUboSlots + 1u) * kUboStride,
                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                              nxrt::gfx::MemoryUse::Upload, &ubo_buf_, "studio_ubo") != VK_SUCCESS)
            return false;

        // Allocate stage UBO descriptor set
        VkDescriptorSetAllocateInfo sai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sai.descriptorPool = desc_pool_;
        sai.descriptorSetCount = 1;
        sai.pSetLayouts = &stage_ds_layout_;
        if (vkAllocateDescriptorSets(d, &sai, &stage_ds_) != VK_SUCCESS) return false;
        VkDescriptorBufferInfo stage_bi = {ubo_buf_.buffer, 0, sizeof(StudioUbo)};
        VkWriteDescriptorSet stage_w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, stage_ds_, 0, 0, 1,
                                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &stage_bi, nullptr};
        vkUpdateDescriptorSets(d, 1, &stage_w, 0, nullptr);

        // Dummy 1x1 textures (white albedo, flat normal, default ORM, black emissive)
        auto upload_1x1 = [&](const uint8_t rgba[4], nxrt::gfx::Image& img, const char* name) -> bool {
            nxrt::gfx::ImageDesc id;
            id.format = VK_FORMAT_R8G8B8A8_UNORM;
            id.width = 1; id.height = 1;
            id.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            id.name = name;
            if (dev.create_image(id, &img) != VK_SUCCESS) return false;
            nxrt::gfx::Buffer stg;
            if (dev.create_buffer(4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, nxrt::gfx::MemoryUse::Upload, &stg, name) != VK_SUCCESS)
                return false;
            std::memcpy(stg.mapped, rgba, 4);
            dev.flush_buffer(stg);
            dev.submit_once([&](VkCommandBuffer cb) {
                img_barrier(cb, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                VkBufferImageCopy r = {};
                r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                r.imageExtent = {1, 1, 1};
                vkCmdCopyBufferToImage(cb, stg.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
                img_barrier(cb, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            });
            dev.destroy_buffer(stg);
            return true;
        };
        const uint8_t white[4]   = {255, 255, 255, 255};
        const uint8_t flat_n[4]  = {128, 128, 255, 255};
        const uint8_t def_orm[4] = {10,  96,  255, 255};
        const uint8_t black[4]   = {0,   0,   0,   255};
        if (!upload_1x1(white,   dummy_white_,  "studio_white")) return false;
        if (!upload_1x1(flat_n,  dummy_normal_, "studio_flat_nrm")) return false;
        if (!upload_1x1(def_orm, dummy_orm_,    "studio_def_orm")) return false;
        if (!upload_1x1(black,   dummy_black_,  "studio_black")) return false;

        // Main offscreen resolve/sampled RT (1280x720 RGBA16F)
        nxrt::gfx::ImageDesc cid;
        cid.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        cid.width = kViewportW; cid.height = kViewportH;
        cid.samples = VK_SAMPLE_COUNT_1_BIT;
        cid.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        cid.name = "studio_rt_color";
        if (dev.create_image(cid, &rt_color_) != VK_SUCCESS) return false;

        if (msaa_samples_ > VK_SAMPLE_COUNT_1_BIT) {
            nxrt::gfx::ImageDesc mid;
            mid.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            mid.width = kViewportW; mid.height = kViewportH;
            mid.samples = msaa_samples_;
            mid.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            mid.name = "studio_rt_msaa_color";
            if (dev.create_image(mid, &rt_msaa_color_) != VK_SUCCESS) return false;
        }

        nxrt::gfx::ImageDesc did;
        did.format = VK_FORMAT_D32_SFLOAT;
        did.width = kViewportW; did.height = kViewportH;
        did.samples = msaa_samples_;
        did.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        did.name = "studio_rt_depth";
        if (dev.create_image(did, &rt_depth_) != VK_SUCCESS) return false;

        // Lightweight 1024x1024 D32F key-light shadow map (rendered only on dirty frames -> 0.00 ms when static)
        nxrt::gfx::ImageDesc sid;
        sid.format = VK_FORMAT_D32_SFLOAT;
        sid.width = kShadowDim; sid.height = kShadowDim;
        sid.samples = VK_SAMPLE_COUNT_1_BIT;
        sid.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        sid.name = "studio_shadow_depth";
        if (dev.create_image(sid, &shadow_depth_) != VK_SUCCESS) return false;

        // Single shared Portrait Atlas (16x16 = 256 LRU tiles of 160x160 -> 2560x2560 RGBA8)
        // Uses EXACTLY ONE ImGui VkDescriptorSet forever so the 256-slot ImGui pool can never overflow.
        nxrt::gfx::ImageDesc paid;
        paid.format = VK_FORMAT_R8G8B8A8_UNORM;
        paid.width = kPortraitAtlasDim; paid.height = kPortraitAtlasDim;
        paid.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        paid.name = "studio_portrait_atlas";
        const bool atlas_ok = (dev.create_image(paid, &portrait_atlas_) == VK_SUCCESS);

        // Initialize resolve RT + Portrait Atlas to clean initial layouts in one submit.
        dev.submit_once([&](VkCommandBuffer cb) {
            img_barrier(cb, rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            ca.imageView = rt_color_.view;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {kViewportW, kViewportH}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &ca;
            vkCmdBeginRendering(cb, &ri);
            vkCmdEndRendering(cb);
            img_barrier(cb, rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            // Initialize shadow map to 1.0 in DEPTH_STENCIL_READ_ONLY_OPTIMAL so portrait/mesh binds are always valid.
            img_barrier(cb, shadow_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo sda = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            sda.imageView = shadow_depth_.view;
            sda.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            sda.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            sda.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            sda.clearValue.depthStencil = {1.0f, 0};
            VkRenderingInfo sri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            sri.renderArea = {{0, 0}, {kShadowDim, kShadowDim}};
            sri.layerCount = 1;
            sri.pDepthAttachment = &sda;
            vkCmdBeginRendering(cb, &sri);
            vkCmdEndRendering(cb);
            img_barrier(cb, shadow_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            if (atlas_ok && portrait_atlas_) {
                img_barrier(cb, portrait_atlas_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                VkClearColorValue zero_col = {{0.f, 0.f, 0.f, 0.f}};
                VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, portrait_atlas_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero_col, 1, &sr);
                img_barrier(cb, portrait_atlas_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        });
        rt_in_read_layout_ = true;

        rt_hud_handle_ = nxrt::play::register_external_hud_texture(reinterpret_cast<uint64_t>(rt_color_.view));
        if (atlas_ok && portrait_atlas_) {
            const uint64_t ah = nxrt::play::register_external_hud_texture(reinterpret_cast<uint64_t>(portrait_atlas_.view));
            portrait_atlas_handle_.store(ah, std::memory_order_release);
            dev.create_buffer(static_cast<VkDeviceSize>(kUboSlots) * kPortraitUploadsPerFrame * kPortraitByteSize,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, nxrt::gfx::MemoryUse::Upload,
                              &portrait_upload_buf_, "studio_portrait_upload");
        }

        // Portrait offscreen target (160x160 1x RGBA8 + D32F + readback buffer)
        nxrt::gfx::ImageDesc pid;
        pid.format = VK_FORMAT_R8G8B8A8_UNORM;
        pid.width = kPortraitDim; pid.height = kPortraitDim;
        pid.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        pid.name = "studio_portrait_color";
        dev.create_image(pid, &port_color_);

        nxrt::gfx::ImageDesc pdid;
        pdid.format = VK_FORMAT_D32_SFLOAT;
        pdid.width = kPortraitDim; pdid.height = kPortraitDim;
        pdid.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        pdid.name = "studio_portrait_depth";
        dev.create_image(pdid, &port_depth_);

        dev.create_buffer(static_cast<VkDeviceSize>(kPortraitDim) * kPortraitDim * 4u,
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT, nxrt::gfx::MemoryUse::Readback,
                          &port_readback_, "studio_portrait_rb");

        gpu_ready_ = true;
        NXLOG_I(kTag, "StudioViewport GPU ready (%ux%u RGBA16F %ux MSAA, handle=0x%llx)",
                kViewportW, kViewportH, static_cast<unsigned>(msaa_samples_),
                static_cast<unsigned long long>(rt_hud_handle_));
        return true;
    }

    void destroy_gpu_part(nxrt::gfx::Device& dev, GpuPart& p) {
        if (p.asset) {
            ontos_free(p.asset);
            p.asset = nullptr;
        }
        if (!p.mat_sets.empty() && desc_pool_) {
            vkFreeDescriptorSets(dev.device(), desc_pool_, static_cast<uint32_t>(p.mat_sets.size()), p.mat_sets.data());
            p.mat_sets.clear();
        }
        for (auto& img : p.textures) {
            if (img) dev.destroy_image(img);
        }
        p.textures.clear();
        if (p.vbo) dev.destroy_buffer(p.vbo);
        if (p.ibo) dev.destroy_buffer(p.ibo);
        if (p.bone_ssbo) dev.destroy_buffer(p.bone_ssbo);
    }

    void destroy_gpu(nxrt::gfx::Device& dev) {
        if (!gpu_ready_) return;
        dev.wait_idle();
        if (rt_hud_handle_) {
            nxrt::play::destroy_hud_texture(rt_hud_handle_);
            rt_hud_handle_ = 0;
        }
        if (const uint64_t ah = portrait_atlas_handle_.exchange(0, std::memory_order_acq_rel)) {
            nxrt::play::destroy_hud_texture(ah);
        }
        {
            std::lock_guard<std::mutex> plk(portrait_mu_);
            for (auto& sl : atlas_slots_) sl = {};
            for (auto& [k, pe] : portraits_) {
                pe.atlas_slot = -1;
                pe.disk_checked = false;
                pe.pending_upload = false;
                pe.rgba.clear();
            }
        }
        if (portrait_upload_buf_) dev.destroy_buffer(portrait_upload_buf_);
        if (portrait_atlas_) dev.destroy_image(portrait_atlas_);
        for (auto& [k, b] : gpu_cache_) {
            destroy_gpu_part(dev, b->main_part);
            for (auto& att : b->attaches) {
                if (att.active) destroy_gpu_part(dev, att.part);
            }
        }
        gpu_cache_.clear();
        if (shot_readback_) dev.destroy_buffer(shot_readback_);
        if (port_readback_) dev.destroy_buffer(port_readback_);
        if (port_color_) dev.destroy_image(port_color_);
        if (port_depth_) dev.destroy_image(port_depth_);
        if (rt_msaa_color_) dev.destroy_image(rt_msaa_color_);
        if (rt_color_) dev.destroy_image(rt_color_);
        if (rt_depth_) dev.destroy_image(rt_depth_);
        if (shadow_depth_) dev.destroy_image(shadow_depth_);
        if (dummy_white_) dev.destroy_image(dummy_white_);
        if (dummy_normal_) dev.destroy_image(dummy_normal_);
        if (dummy_orm_) dev.destroy_image(dummy_orm_);
        if (dummy_black_) dev.destroy_image(dummy_black_);
        if (ubo_buf_) dev.destroy_buffer(ubo_buf_);
        VkDevice d = dev.device();
        for (VkPipeline p : {pipe_bg_, pipe_stage_, pipe_shadow_cull_, pipe_shadow_nocull_,
                             pipe_opaque_cull_, pipe_opaque_nocull_,
                             pipe_blend_nocull_, pipe_add_nocull_, pipe_port_cull_, pipe_port_nocull_}) {
            if (p) vkDestroyPipeline(d, p, nullptr);
        }
        for (VkShaderModule m : {vs_, fs_, shadow_vs_, shadow_fs_, bg_vs_, bg_fs_, stage_vs_, stage_fs_}) {
            if (m) vkDestroyShaderModule(d, m, nullptr);
        }
        if (desc_pool_) vkDestroyDescriptorPool(d, desc_pool_, nullptr);
        if (pipe_layout_) vkDestroyPipelineLayout(d, pipe_layout_, nullptr);
        if (stage_pipe_layout_) vkDestroyPipelineLayout(d, stage_pipe_layout_, nullptr);
        if (bg_pipe_layout_) vkDestroyPipelineLayout(d, bg_pipe_layout_, nullptr);
        if (ds_layout_) vkDestroyDescriptorSetLayout(d, ds_layout_, nullptr);
        if (stage_ds_layout_) vkDestroyDescriptorSetLayout(d, stage_ds_layout_, nullptr);
        if (shadow_sampler_) {
            vkDestroySampler(d, shadow_sampler_, nullptr);
            shadow_sampler_ = VK_NULL_HANDLE;
        }
        for (VkSampler& s : samplers_) {
            if (s) {
                vkDestroySampler(d, s, nullptr);
                s = VK_NULL_HANDLE;
            }
        }
        sampler_ = VK_NULL_HANDLE;
        stage_ds_ = VK_NULL_HANDLE;
        gpu_ready_ = false;
    }

    static uint8_t classify_m3_material(bool is_character, const char* mat_name, const char* alb_tex_name) {
        if (!is_character) return 0u;
        std::string m = mat_name ? to_lower_ascii(mat_name) : std::string{};
        std::string t = alb_tex_name ? to_lower_ascii(alb_tex_name) : std::string{};
        auto has = [&](const char* kw) {
            return m.find(kw) != std::string::npos || t.find(kw) != std::string::npos;
        };
        // Eyebrows / eyelashes / eyeline belong to hair/line rather than eye jewel cornea
        if (has("eyebrow") || has("eyelash") || has("eyeline") || has("mayu") || has("matsuge")) return 2u;
        if (has("eye") || has("hitomi") || has("iris")) return 3u;
        if (has("hair") || has("kami")) return 2u;
        if (has("skin") || has("face") || has("hada") || has("mouth") || has("lip")) return 1u;
        if (has("cloth") || has("skirt") || has("cape") || has("mant") || has("ribbon") || has("dress")) return 4u;
        return 0u;
    }

    bool upload_gpu_part(nxrt::gfx::Device& dev, DecodedPart& src, GpuPart& dst, bool keep_asset, bool is_character) {
        const auto& info = src.info;
        if (!info.vertex_count || !info.index_count) return false;
        dst.vert_count = info.vertex_count;
        dst.clip_count = info.clip_count;
        dst.bone_count = info.bone_count;
        dst.initial_clip = src.initial_clip;
        dst.facial_info = src.facial_info;
        dst.facial_ids = keep_asset ? resolve_facial_ids(src.asset) : FacialIds{};
        dst.base_body_skin_mats = src.skin_mats;
        dst.base_body_model_mats = src.model_mats;
        dst.cur_skin_mats = src.skin_mats;
        dst.cur_model_mats = src.model_mats;
        dst.slot_bones_dirty = {false, false, false};
        dst.slot_morphs_dirty = {false, false, false};
        dst.vbo_stride = 0;
        dst.morphed_verts.clear();
        dst.bone_parents.clear();
        dst.bone_inv_binds.clear();
        dst.bone_topo.clear();
        if (info.bone_count > 0 && info.bones) {
            dst.bone_parents.resize(info.bone_count, -1);
            dst.bone_inv_binds.resize(info.bone_count, mat4_identity());
            for (uint32_t bi = 0; bi < info.bone_count; ++bi) {
                dst.bone_parents[bi] = info.bones[bi].parent_index;
                std::memcpy(dst.bone_inv_binds[bi].data(), info.bones[bi].inv_bind_mat, 64);
            }
            std::vector<uint8_t> visited(info.bone_count, 0);
            dst.bone_topo.reserve(info.bone_count);
            for (uint32_t pass = 0; pass < info.bone_count && dst.bone_topo.size() < info.bone_count; ++pass) {
                bool progress = false;
                for (uint32_t bi = 0; bi < info.bone_count; ++bi) {
                    if (visited[bi]) continue;
                    const int32_t par = dst.bone_parents[bi];
                    if (par < 0 || static_cast<uint32_t>(par) >= info.bone_count || visited[static_cast<uint32_t>(par)]) {
                        visited[bi] = 1;
                        dst.bone_topo.push_back(bi);
                        progress = true;
                    }
                }
                if (!progress) {
                    for (uint32_t bi = 0; bi < info.bone_count; ++bi) {
                        if (!visited[bi]) dst.bone_topo.push_back(bi);
                    }
                    break;
                }
            }
        }

        const VkDeviceSize vb_sz = static_cast<VkDeviceSize>(info.vertex_count) * sizeof(OntosVertex);
        const VkDeviceSize ib_sz = static_cast<VkDeviceSize>(info.index_count) * sizeof(uint32_t);
        const VkDeviceSize raw_bone_sz = std::max<VkDeviceSize>(64, src.skin_mats.size() * sizeof(float));
        dst.bone_stride = (raw_bone_sz + 255u) & ~static_cast<VkDeviceSize>(255u);
        const VkDeviceSize bone_ring_sz = dst.bone_stride * kUboSlots;

        const bool use_morph_ring = keep_asset &&
                                    dst.facial_info.morph_count > 0 &&
                                    dst.facial_info.morph_vert_max > dst.facial_info.morph_vert_min &&
                                    dst.facial_info.morph_vert_max <= info.vertex_count;
        if (use_morph_ring) {
            dst.vbo_stride = (vb_sz + 255u) & ~static_cast<VkDeviceSize>(255u);
            if (dev.create_buffer(dst.vbo_stride * kUboSlots, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                  nxrt::gfx::MemoryUse::Upload, &dst.vbo, "studio_vb_morph") != VK_SUCCESS)
                return false;
            for (uint32_t sl = 0; sl < kUboSlots; ++sl) {
                std::memcpy(static_cast<uint8_t*>(dst.vbo.mapped) + sl * dst.vbo_stride, info.vertices, vb_sz);
            }
            dev.flush_buffer(dst.vbo);
            dst.morphed_verts.resize(dst.facial_info.morph_vert_max - dst.facial_info.morph_vert_min);
        } else {
            if (dev.create_buffer(vb_sz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, nxrt::gfx::MemoryUse::Upload, &dst.vbo, "studio_vb") != VK_SUCCESS)
                return false;
            std::memcpy(dst.vbo.mapped, info.vertices, vb_sz);
            dev.flush_buffer(dst.vbo);
        }

        if (dev.create_buffer(ib_sz, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, nxrt::gfx::MemoryUse::Upload, &dst.ibo, "studio_ib") != VK_SUCCESS)
            return false;
        std::memcpy(dst.ibo.mapped, info.indices, ib_sz);
        dev.flush_buffer(dst.ibo);

        if (dev.create_buffer(bone_ring_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nxrt::gfx::MemoryUse::Upload, &dst.bone_ssbo, "studio_bones") != VK_SUCCESS)
            return false;
        for (uint32_t sl = 0; sl < kUboSlots; ++sl) {
            std::memcpy(static_cast<uint8_t*>(dst.bone_ssbo.mapped) + sl * dst.bone_stride,
                        src.skin_mats.data(), src.skin_mats.size() * sizeof(float));
        }
        dev.flush_buffer(dst.bone_ssbo);

        // Upload native BCn / RGBA8 textures in a single batched submit_once!
        dst.textures.resize(info.texture_count);
        struct StagedTex {
            uint32_t idx;
            uint32_t w, h;
            nxrt::gfx::Buffer stg;
        };
        std::vector<StagedTex> staged;
        staged.reserve(info.texture_count);
        for (uint32_t i = 0; i < info.texture_count; ++i) {
            const auto& t = info.textures[i];
            const VkFormat vkfmt = to_vk_format(t.format);
            if (vkfmt == VK_FORMAT_UNDEFINED || !t.data || !t.data_size || !t.width || !t.height) continue;
            nxrt::gfx::ImageDesc id;
            id.format = vkfmt;
            id.width = t.width;
            id.height = t.height;
            id.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            id.name = t.name ? t.name : "studio_tex";
            if (dev.create_image(id, &dst.textures[i]) != VK_SUCCESS) continue;
            nxrt::gfx::Buffer sb;
            if (dev.create_buffer(t.data_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, nxrt::gfx::MemoryUse::Upload, &sb, "studio_tex_stg") != VK_SUCCESS) {
                dev.destroy_image(dst.textures[i]);
                continue;
            }
            std::memcpy(sb.mapped, t.data, t.data_size);
            dev.flush_buffer(sb);
            staged.push_back({i, t.width, t.height, sb});
        }
        if (!staged.empty()) {
            dev.submit_once([&](VkCommandBuffer cb) {
                for (const auto& s : staged) {
                    img_barrier(cb, dst.textures[s.idx].image, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                    VkBufferImageCopy r = {};
                    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    r.imageExtent = {s.w, s.h, 1};
                    vkCmdCopyBufferToImage(cb, s.stg.buffer, dst.textures[s.idx].image,
                                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
                    img_barrier(cb, dst.textures[s.idx].image, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                }
            });
            for (auto& s : staged) dev.destroy_buffer(s.stg);
        }

        // Materials & per-material descriptor sets (6 bindings: UBO, Bones, Albedo, Normal, ORM/SPM, Emissive/GLO)
        const uint32_t mcount = std::max(1u, info.material_count);
        dst.materials.resize(mcount);
        dst.mat_sets.resize(mcount, VK_NULL_HANDLE);
        std::vector<VkDescriptorSetLayout> layouts(mcount, ds_layout_);
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = desc_pool_;
        ai.descriptorSetCount = mcount;
        ai.pSetLayouts = layouts.data();
        if (vkAllocateDescriptorSets(dev.device(), &ai, dst.mat_sets.data()) != VK_SUCCESS) {
            dst.mat_sets.clear();
            return false;
        }

        for (uint32_t i = 0; i < mcount; ++i) {
            VkImageView alb_v = dummy_white_.view;
            VkImageView nrm_v = dummy_normal_.view;
            VkImageView orm_v = dummy_orm_.view;
            VkImageView emi_v = dummy_black_.view;
            auto& mm = dst.materials[i];
            VkSampler mat_sampler = sampler_;
            if (i < info.material_count) {
                const auto& sm = info.materials[i];
                const int su = std::clamp<int>(sm.wrap_u, 0, 2);
                const int sv = std::clamp<int>(sm.wrap_v, 0, 2);
                if (samplers_[su * 3 + sv]) mat_sampler = samplers_[su * 3 + sv];
                mm.base_color[0] = sm.base_color[0] > 0.01f ? sm.base_color[0] : 1.f;
                mm.base_color[1] = sm.base_color[1] > 0.01f ? sm.base_color[1] : 1.f;
                mm.base_color[2] = sm.base_color[2] > 0.01f ? sm.base_color[2] : 1.f;
                mm.base_color[3] = (sm.alpha_blend != 0) ? std::clamp(sm.base_color[3], 0.f, 1.f) : 1.f;
                mm.alpha_test_ref = sm.alpha_test_ref;
                mm.has_alpha_test = sm.has_alpha_test != 0;
                mm.alpha_blend = sm.alpha_blend;
                mm.double_sided = sm.double_sided != 0;
                mm.is_outline = sm.is_outline != 0;
                mm.emissive_is_mask = sm.emissive_is_mask != 0;
                mm.is_character = is_character;
                const char* alb_tname = nullptr;
                if (sm.albedo_tex >= 0 && static_cast<uint32_t>(sm.albedo_tex) < dst.textures.size() &&
                    dst.textures[sm.albedo_tex]) {
                    alb_v = dst.textures[sm.albedo_tex].view;
                    if (info.textures && static_cast<uint32_t>(sm.albedo_tex) < info.texture_count) {
                        alb_tname = info.textures[sm.albedo_tex].name;
                    }
                }
                mm.mat_class = classify_m3_material(is_character, sm.name, alb_tname);
                if (sm.normal_tex >= 0 && static_cast<uint32_t>(sm.normal_tex) < dst.textures.size() &&
                    dst.textures[sm.normal_tex]) {
                    nrm_v = dst.textures[sm.normal_tex].view;
                    mm.has_normal = true;
                }
                if (sm.orm_tex >= 0 && static_cast<uint32_t>(sm.orm_tex) < dst.textures.size() &&
                    dst.textures[sm.orm_tex]) {
                    orm_v = dst.textures[sm.orm_tex].view;
                    mm.orm_mode = 1;
                    if (info.textures && static_cast<uint32_t>(sm.orm_tex) < info.texture_count &&
                        info.textures[sm.orm_tex].name) {
                        std::string tname = to_lower_ascii(info.textures[sm.orm_tex].name);
                        if (tname.find("_mtl") != std::string::npos) {
                            mm.orm_mode = 2; // Single-channel grayscale metalness map: never darken AO with B=0!
                        } else if (tname.find("_spc") != std::string::npos) {
                            mm.orm_mode = 3; // Single-channel grayscale specular/gloss map
                        }
                    }
                }
                if (sm.emissive_is_mask == 2) {
                    // Self-emissive untextured solid-color glow (e.g. Vess rings, Godfrey/Kasandra core lines).
                    emi_v = dummy_white_.view;
                    mm.has_emissive = true;
                    mm.emissive_is_mask = true;
                } else if (sm.emissive_tex >= 0 && static_cast<uint32_t>(sm.emissive_tex) < dst.textures.size() &&
                           dst.textures[sm.emissive_tex]) {
                    emi_v = dst.textures[sm.emissive_tex].view;
                    mm.has_emissive = true;
                }
            }

            VkDescriptorBufferInfo ubo_bi = {ubo_buf_.buffer, 0, sizeof(StudioUbo)};
            VkDescriptorBufferInfo ssbo_bi = {dst.bone_ssbo.buffer, 0, dst.bone_stride};
            VkDescriptorImageInfo alb_ii = {mat_sampler, alb_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo nrm_ii = {mat_sampler, nrm_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo orm_ii = {mat_sampler, orm_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo emi_ii = {mat_sampler, emi_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo shd_ii = {shadow_sampler_, shadow_depth_.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet writes[7] = {};
            writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &ubo_bi, nullptr};
            writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, nullptr, &ssbo_bi, nullptr};
            writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &alb_ii, nullptr, nullptr};
            writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 3, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &nrm_ii, nullptr, nullptr};
            writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 4, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &orm_ii, nullptr, nullptr};
            writes[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 5, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &emi_ii, nullptr, nullptr};
            writes[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dst.mat_sets[i], 6, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shd_ii, nullptr, nullptr};
            vkUpdateDescriptorSets(dev.device(), 7, writes, 0, nullptr);
        }

        dst.submeshes.assign(info.submeshes, info.submeshes + info.submesh_count);
        dst.vis_mask = src.vis_mask;
        if (keep_asset) {
            dst.asset = src.asset;
            src.asset = nullptr;
        }
        return true;
    }

    void draw_gpu_part(VkCommandBuffer cb, const GpuPart& p, const Mat4& xform,
                       uint32_t ubo_dyn_offset, uint32_t bone_slot, bool portrait_mode, uint8_t pass_mode) {
        if (!p.vbo || !p.ibo || p.mat_sets.empty()) return;
        VkDeviceSize off = (p.vbo_stride > 0) ? (static_cast<VkDeviceSize>(bone_slot) * p.vbo_stride) : 0u;
        vkCmdBindVertexBuffers(cb, 0, 1, &p.vbo.buffer, &off);
        vkCmdBindIndexBuffer(cb, p.ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
        const uint32_t dyn_offsets[2] = {ubo_dyn_offset, static_cast<uint32_t>(bone_slot * p.bone_stride)};

        VkPipeline cur_pipe = VK_NULL_HANDLE;
        for (const auto& sm : p.submeshes) {
            if (!sm.is_base_lod) continue;
            if (sm.vis_group > 0 && sm.vis_group <= 64 && ((p.vis_mask >> (sm.vis_group - 1)) & 1ull) == 0)
                continue;
            const uint32_t mi = sm.material_index < p.materials.size() ? sm.material_index : 0u;
            const auto& mm = p.materials[mi];
            if (mm.is_outline) continue;
            if (mm.alpha_blend != pass_mode) continue;
            if (portrait_mode && pass_mode != 0) continue;

            VkPipeline want = VK_NULL_HANDLE;
            if (portrait_mode) {
                want = mm.double_sided ? pipe_port_nocull_ : pipe_port_cull_;
            } else if (pass_mode == 2) {
                want = pipe_add_nocull_;
            } else if (pass_mode == 1) {
                want = pipe_blend_nocull_;
            } else {
                want = mm.double_sided ? pipe_opaque_nocull_ : pipe_opaque_cull_;
            }
            if (want != cur_pipe) {
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
                cur_pipe = want;
            }

            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout_, 0, 1,
                                    &p.mat_sets[mi], 2, dyn_offsets);

            StudioPush pc{};
            std::memcpy(pc.model_xform, xform.data(), 64);
            pc.mat_params[0] = mm.alpha_test_ref;
            pc.mat_params[1] = mm.has_normal ? 1.f : 0.f;
            pc.mat_params[2] = mm.has_alpha_test ? 1.f : 0.f;
            pc.mat_params[3] = static_cast<float>(mm.alpha_blend);
            pc.base_color[0] = mm.base_color[0];
            pc.base_color[1] = mm.base_color[1];
            pc.base_color[2] = mm.base_color[2];
            pc.base_color[3] = mm.base_color[3];
            pc.pbr_params[0] = static_cast<float>(mm.orm_mode);
            pc.pbr_params[1] = mm.has_emissive ? 1.f : 0.f;
            pc.pbr_params[2] = mm.emissive_is_mask ? 1.f : 0.f;
            pc.pbr_params[3] = 1.45f;
            pc.style_params[0] = static_cast<float>(mm.mat_class);
            pc.style_params[1] = mm.is_character ? 1.f : 0.f;
            pc.style_params[2] = 0.f;
            pc.style_params[3] = 0.f;
            vkCmdPushConstants(cb, pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(pc), &pc);
            vkCmdDrawIndexed(cb, sm.index_count, 1, sm.index_offset, static_cast<int32_t>(sm.vertex_offset), 0);
        }
    }

    void draw_shadow_part(VkCommandBuffer cb, const GpuPart& p, const Mat4& xform,
                          uint32_t ubo_dyn_offset, uint32_t bone_slot) {
        if (!p.vbo || !p.ibo || p.mat_sets.empty() || !pipe_shadow_cull_ || !pipe_shadow_nocull_) return;
        VkDeviceSize off = (p.vbo_stride > 0) ? (static_cast<VkDeviceSize>(bone_slot) * p.vbo_stride) : 0u;
        vkCmdBindVertexBuffers(cb, 0, 1, &p.vbo.buffer, &off);
        vkCmdBindIndexBuffer(cb, p.ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
        const uint32_t dyn_offsets[2] = {ubo_dyn_offset, static_cast<uint32_t>(bone_slot * p.bone_stride)};

        VkPipeline cur_pipe = VK_NULL_HANDLE;
        for (const auto& sm : p.submeshes) {
            if (!sm.is_base_lod) continue;
            if (sm.vis_group > 0 && sm.vis_group <= 64 && ((p.vis_mask >> (sm.vis_group - 1)) & 1ull) == 0)
                continue;
            const uint32_t mi = sm.material_index < p.materials.size() ? sm.material_index : 0u;
            const auto& mm = p.materials[mi];
            if (mm.is_outline || mm.alpha_blend != 0) continue;

            VkPipeline want = mm.double_sided ? pipe_shadow_nocull_ : pipe_shadow_cull_;
            if (want != cur_pipe) {
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
                cur_pipe = want;
            }
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout_, 0, 1,
                                    &p.mat_sets[mi], 2, dyn_offsets);
            StudioPush pc{};
            std::memcpy(pc.model_xform, xform.data(), 64);
            pc.mat_params[0] = mm.alpha_test_ref;
            pc.mat_params[2] = mm.has_alpha_test ? 1.f : 0.f;
            vkCmdPushConstants(cb, pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(pc), &pc);
            vkCmdDrawIndexed(cb, sm.index_count, 1, sm.index_offset, static_cast<int32_t>(sm.vertex_offset), 0);
        }
    }

    void draw_studio_stage(VkCommandBuffer cb, const GpuBundle& b, uint32_t ubo_dyn_offset, Vec3 foot_delta) {
        if (!pipe_stage_ || !stage_ds_) return;
        const Vec3 size = b.bounds_max - b.bounds_min;
        const float cx = (b.bounds_min.x + b.bounds_max.x) * 0.5f;
        const float cz = (b.bounds_min.z + b.bounds_max.z) * 0.5f;
        const float horiz = std::max(size.x, size.z);
        const float stage_r = std::clamp(std::max(horiz * 1.15f, size.y * 0.65f), 0.55f, 18.0f);
        const float bob_s = b.hover_on_stage ? std::sin(b.hover_phase) : 0.f;

        StagePush sp{};
        sp.center_rad[0] = cx;
        sp.center_rad[1] = b.bounds_min.y - (b.hover_on_stage ? b.hover_drop : 0.004f);
        sp.center_rad[2] = cz;
        sp.center_rad[3] = stage_r;
        const float sh_scale = b.hover_on_stage ? (1.18f + 0.06f * bob_s) : 1.0f;
        sp.shadow_params[0] = std::max(0.18f, size.x * 0.44f) * sh_scale;
        sp.shadow_params[1] = std::max(0.18f, size.z * 0.44f) * sh_scale;
        sp.shadow_params[2] = b.hover_on_stage ? (0.68f + 0.14f * bob_s) : 0.f;
        sp.shadow_params[3] = b.hover_on_stage ? (0.42f - 0.06f * bob_s) : 0.72f;
        sp.foot_offset[0] = foot_delta.x;
        sp.foot_offset[1] = foot_delta.z;
        sp.foot_offset[2] = std::max(0.f, foot_delta.y);
        sp.foot_offset[3] = 0.f;

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_stage_);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, stage_pipe_layout_, 0, 1,
                                &stage_ds_, 1, &ubo_dyn_offset);
        vkCmdPushConstants(cb, stage_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(sp), &sp);
        vkCmdDraw(cb, 6, 1, 0, 0);
    }

    void write_camera_ubo_matrices(nxrt::gfx::Device& dev, uint32_t ubo_slot,
                                   const Mat4& view, const Mat4& proj,
                                   Vec3 eye, Vec3 target,
                                   float yaw_hint, float pitch_hint,
                                   const Vec3* shadow_center = nullptr, float shadow_radius = 0.f,
                                   StudioTheme theme = StudioTheme::Aether, float theme_time = 0.f) {
        const Mat4 vp = mat4_mul(proj, view);

        // Theme-tuned 3/4 sculptural studio lighting (strictly energy-conserving with albedo / PI in shader).
        const Vec3 fwd = norm3(target - eye);
        const Vec3 right = norm3(cross3(fwd, {0.f, 1.f, 0.f}));
        const Vec3 up = cross3(right, fwd);
        const bool is_obsidian = (theme == StudioTheme::Obsidian);
        const Vec3 key_l = is_obsidian
            ? norm3((right * 0.68f) + (up * 0.78f) - (fwd * 0.44f))
            : norm3((right * 0.78f) + (up * 0.58f) - (fwd * 0.56f));
        const Vec3 fill_l = norm3((right * -0.84f) + (up * 0.22f) - (fwd * 0.30f));
        const Vec3 rim_l = norm3((right * -0.35f) + (up * 0.58f) + (fwd * 0.85f));

        StudioUbo ubo{};
        std::memcpy(ubo.view_proj, vp.data(), 64);
        Mat4 lvp = mat4_identity();
        if (shadow_center && shadow_radius > 0.01f) {
            const float sr = std::max(0.25f, shadow_radius * 1.24f);
            const Vec3 l_eye = *shadow_center + key_l * (sr * 2.2f);
            const Vec3 l_up = (std::fabs(key_l.y) > 0.92f) ? Vec3{0.f, 0.f, 1.f} : Vec3{0.f, 1.f, 0.f};
            const Mat4 l_view = mat4_look_at(l_eye, *shadow_center, l_up);
            const Mat4 l_proj = mat4_ortho_vk(sr, 0.05f * sr, 4.5f * sr);
            lvp = mat4_mul(l_proj, l_view);
            ubo.shadow_info[0] = 1.0f;
            ubo.shadow_info[1] = 1.0f / static_cast<float>(kShadowDim);
            ubo.shadow_info[2] = sr * 0.0085f;
            ubo.shadow_info[3] = 0.0018f;
        }
        std::memcpy(ubo.light_vp, lvp.data(), 64);
        ubo.cam_pos[0] = eye.x; ubo.cam_pos[1] = eye.y; ubo.cam_pos[2] = eye.z; ubo.cam_pos[3] = 1.f;
        ubo.key_dir[0] = key_l.x; ubo.key_dir[1] = key_l.y; ubo.key_dir[2] = key_l.z;
        ubo.fill_dir[0] = fill_l.x; ubo.fill_dir[1] = fill_l.y; ubo.fill_dir[2] = fill_l.z;
        ubo.rim_dir[0] = rim_l.x; ubo.rim_dir[1] = rim_l.y; ubo.rim_dir[2] = rim_l.z;

        switch (theme) {
        case StudioTheme::Resonance:
            ubo.key_dir[3] = 2.55f;
            ubo.fill_dir[3] = 0.82f;
            ubo.rim_dir[3] = 0.42f;
            ubo.key_color[0]  = 0.96f; ubo.key_color[1]  = 0.98f; ubo.key_color[2]  = 1.00f; ubo.key_color[3]  = 1.18f;
            ubo.fill_color[0] = 0.54f; ubo.fill_color[1] = 0.78f; ubo.fill_color[2] = 1.00f; ubo.fill_color[3] = -0.04f;
            ubo.rim_color[0]  = 0.38f; ubo.rim_color[1]  = 0.90f; ubo.rim_color[2]  = 1.00f; ubo.rim_color[3]  = 0.f;
            ubo.amb_ground[0] = 0.032f; ubo.amb_ground[1] = 0.068f; ubo.amb_ground[2] = 0.115f;
            ubo.amb_sky[0]    = 0.105f; ubo.amb_sky[1]    = 0.185f; ubo.amb_sky[2]    = 0.285f;
            break;
        case StudioTheme::CloudSea:
            ubo.key_dir[3] = 2.72f;
            ubo.fill_dir[3] = 0.92f;
            ubo.rim_dir[3] = 0.24f;
            ubo.key_color[0]  = 1.00f; ubo.key_color[1]  = 0.96f; ubo.key_color[2]  = 0.86f; ubo.key_color[3]  = 0.95f;
            ubo.fill_color[0] = 0.76f; ubo.fill_color[1] = 0.89f; ubo.fill_color[2] = 1.00f; ubo.fill_color[3] = 0.10f;
            ubo.rim_color[0]  = 0.98f; ubo.rim_color[1]  = 0.94f; ubo.rim_color[2]  = 0.84f; ubo.rim_color[3]  = 0.f;
            ubo.amb_ground[0] = 0.135f; ubo.amb_ground[1] = 0.155f; ubo.amb_ground[2] = 0.175f;
            ubo.amb_sky[0]    = 0.175f; ubo.amb_sky[1]    = 0.245f; ubo.amb_sky[2]    = 0.345f;
            break;
        case StudioTheme::Obsidian:
            ubo.key_dir[3] = 2.95f;
            ubo.fill_dir[3] = 0.42f;
            ubo.rim_dir[3] = 0.36f;
            ubo.key_color[0]  = 1.00f; ubo.key_color[1]  = 0.93f; ubo.key_color[2]  = 0.82f; ubo.key_color[3]  = 1.38f;
            ubo.fill_color[0] = 0.62f; ubo.fill_color[1] = 0.70f; ubo.fill_color[2] = 0.82f; ubo.fill_color[3] = -0.08f;
            ubo.rim_color[0]  = 0.96f; ubo.rim_color[1]  = 0.82f; ubo.rim_color[2]  = 0.56f; ubo.rim_color[3]  = 0.f;
            ubo.amb_ground[0] = 0.022f; ubo.amb_ground[1] = 0.024f; ubo.amb_ground[2] = 0.028f;
            ubo.amb_sky[0]    = 0.078f; ubo.amb_sky[1]    = 0.082f; ubo.amb_sky[2]    = 0.090f;
            break;
        case StudioTheme::Aether:
        default:
            ubo.key_dir[3] = 2.65f;
            ubo.fill_dir[3] = 0.74f;
            ubo.rim_dir[3] = 0.26f;
            ubo.key_color[0]  = 1.00f; ubo.key_color[1]  = 0.95f; ubo.key_color[2]  = 0.88f; ubo.key_color[3]  = 1.00f;
            ubo.fill_color[0] = 0.74f; ubo.fill_color[1] = 0.86f; ubo.fill_color[2] = 1.00f; ubo.fill_color[3] = 0.00f;
            ubo.rim_color[0]  = 0.56f; ubo.rim_color[1]  = 0.80f; ubo.rim_color[2]  = 0.94f; ubo.rim_color[3]  = 0.f;
            ubo.amb_ground[0] = 0.055f; ubo.amb_ground[1] = 0.072f; ubo.amb_ground[2] = 0.098f;
            ubo.amb_sky[0]    = 0.165f; ubo.amb_sky[1]    = 0.195f; ubo.amb_sky[2]    = 0.235f;
            break;
        }
        ubo.theme_info[0] = static_cast<float>(static_cast<uint8_t>(theme));
        ubo.theme_info[1] = theme_time;
        ubo.theme_info[2] = yaw_hint;
        ubo.theme_info[3] = pitch_hint;

        std::memcpy(static_cast<uint8_t*>(ubo_buf_.mapped) + static_cast<size_t>(ubo_slot) * kUboStride,
                    &ubo, sizeof(ubo));
        dev.flush_buffer(ubo_buf_);
    }

    void write_camera_ubo_eye(nxrt::gfx::Device& dev, uint32_t ubo_slot, Vec3 eye, Vec3 target,
                              float yaw_hint, float pitch_hint, float aspect,
                              const Vec3* shadow_center = nullptr, float shadow_radius = 0.f,
                              StudioTheme theme = StudioTheme::Aether, float theme_time = 0.f) {
        const Vec3 diff = eye - target;
        const float dist = std::max(0.15f, std::sqrt(dot3(diff, diff)));
        const Mat4 view = mat4_look_at(eye, target, {0.f, 1.f, 0.f});
        const Mat4 proj = mat4_perspective_vk(38.0f * kPi / 180.0f, aspect,
                                              std::max(0.02f, dist * 0.02f), std::max(50.f, dist * 20.f));
        write_camera_ubo_matrices(dev, ubo_slot, view, proj, eye, target, yaw_hint, pitch_hint,
                                  shadow_center, shadow_radius, theme, theme_time);
    }

    void write_camera_ubo(nxrt::gfx::Device& dev, uint32_t ubo_slot, Vec3 target, float yaw, float pitch, float dist,
                          float aspect, const Vec3* shadow_center = nullptr, float shadow_radius = 0.f,
                          StudioTheme theme = StudioTheme::Aether, float theme_time = 0.f) {
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const Vec3 eye = {
            target.x + dist * cp * sy,
            target.y + dist * sp,
            target.z + dist * cp * cy,
        };
        write_camera_ubo_eye(dev, ubo_slot, eye, target, yaw, pitch, aspect,
                             shadow_center, shadow_radius, theme, theme_time);
    }

    void capture_portrait_once(nxrt::gfx::Device& dev, GpuBundle& b) {
        if (!port_color_ || !port_depth_ || !port_readback_ || b.portrait_captured) return;
        b.portrait_captured = true;

        {
            std::lock_guard<std::mutex> plk(portrait_mu_);
            auto& pe = portraits_[b.key];
            if (pe.atlas_slot >= 0 || pe.pending_upload) return;
            if (!pe.disk_checked) {
                pe.disk_checked = true;
                std::vector<uint8_t> existing;
                if (load_portrait_from_disk(b.key, existing)) {
                    pe.rgba = std::move(existing);
                    pe.pending_upload = true;
                    return;
                }
            }
        }

        const Vec3 size = b.bounds_max - b.bounds_min;
        const float radius = std::max(0.25f, 0.5f * std::sqrt(dot3(size, size)));
        const Vec3 target = b.has_head ? b.head_pos : Vec3{(b.bounds_min.x + b.bounds_max.x) * 0.5f,
                                                           b.bounds_min.y + size.y * 0.65f,
                                                           (b.bounds_min.z + b.bounds_max.z) * 0.5f};
        const float dist = b.has_head ? std::clamp(radius * 0.72f, 0.38f, radius * 1.25f)
                                      : std::max(0.6f, radius * 1.9f);
        write_camera_ubo(dev, kUboSlots, target, -0.35f, 0.08f, dist, 1.0f);

        dev.submit_once([&](VkCommandBuffer cb) {
            img_barrier(cb, port_color_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            img_barrier(cb, port_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

            VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            ca.imageView = port_color_.view;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ca.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};

            VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            da.imageView = port_depth_.view;
            da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            da.clearValue.depthStencil = {1.0f, 0};

            VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {kPortraitDim, kPortraitDim}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &ca;
            ri.pDepthAttachment = &da;

            vkCmdBeginRendering(cb, &ri);
            VkViewport vp = {0.f, 0.f, static_cast<float>(kPortraitDim), static_cast<float>(kPortraitDim), 0.f, 1.f};
            VkRect2D sc = {{0, 0}, {kPortraitDim, kPortraitDim}};
            vkCmdSetViewport(cb, 0, 1, &vp);
            vkCmdSetScissor(cb, 0, 1, &sc);
            draw_gpu_part(cb, b.main_part, b.main_xform, kUboSlots * kUboStride, 0, true, 0);
            if (b.attaches[1].active && b.attaches[1].fixed_xform) {
                draw_gpu_part(cb, b.attaches[1].part, b.attaches[1].xform, kUboSlots * kUboStride, 0, true, 0);
            }
            vkCmdEndRendering(cb);

            img_barrier(cb, port_color_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy r = {};
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.imageExtent = {kPortraitDim, kPortraitDim, 1};
            vkCmdCopyImageToBuffer(cb, port_color_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, port_readback_.buffer, 1, &r);
        });

        dev.invalidate_buffer(port_readback_);
        std::vector<uint8_t> rgba(static_cast<size_t>(kPortraitDim) * kPortraitDim * 4u);
        const auto* src = static_cast<const uint8_t*>(port_readback_.mapped);
        const float half = static_cast<float>(kPortraitDim) * 0.5f;
        for (uint32_t y = 0; y < kPortraitDim; ++y) {
            for (uint32_t x = 0; x < kPortraitDim; ++x) {
                const float dx = (static_cast<float>(x) - half) / half;
                const float dy = (static_cast<float>(y) - half) / half;
                const float t = std::min(1.0f, std::sqrt(dx * dx + dy * dy));
                const float bg_r = 109.f + (30.f - 109.f) * t;
                const float bg_g = 142.f + (51.f - 142.f) * t;
                const float bg_b = 143.f + (61.f - 143.f) * t;
                const size_t idx = (static_cast<size_t>(y) * kPortraitDim + x) * 4u;
                const float a = static_cast<float>(src[idx + 3]) / 255.0f;
                rgba[idx + 0] = static_cast<uint8_t>(std::clamp(src[idx + 0] * a + bg_r * (1.f - a), 0.f, 255.f));
                rgba[idx + 1] = static_cast<uint8_t>(std::clamp(src[idx + 1] * a + bg_g * (1.f - a), 0.f, 255.f));
                rgba[idx + 2] = static_cast<uint8_t>(std::clamp(src[idx + 2] * a + bg_b * (1.f - a), 0.f, 255.f));
                rgba[idx + 3] = 255u;
            }
        }
        save_portrait_to_disk(b.key, rgba);
        {
            std::lock_guard<std::mutex> plk(portrait_mu_);
            auto& pe = portraits_[b.key];
            pe.rgba = std::move(rgba);
            pe.pending_upload = true;
            pe.disk_checked = true;
        }
    }

    void record_portrait_uploads(nxrt::gfx::Device& dev, VkCommandBuffer cb, uint32_t ubo_slot, uint64_t cur_frame) {
        if (!portrait_atlas_ || !portrait_upload_buf_ || !portrait_upload_buf_.mapped ||
            !portrait_atlas_handle_.load(std::memory_order_acquire)) {
            return;
        }
        struct CopyJob {
            uint32_t atlas_slot = 0;
            VkDeviceSize src_offset = 0;
        };
        std::array<CopyJob, kPortraitUploadsPerFrame> jobs{};
        uint32_t job_count = 0;
        const VkDeviceSize ring_base = static_cast<VkDeviceSize>(ubo_slot) * kPortraitUploadsPerFrame * kPortraitByteSize;
        auto* dst_base = static_cast<uint8_t*>(portrait_upload_buf_.mapped);

        {
            std::lock_guard<std::mutex> plk(portrait_mu_);
            for (auto& [k, entry] : portraits_) {
                if (job_count >= kPortraitUploadsPerFrame) break;
                if (entry.atlas_slot >= 0 || !entry.pending_upload) continue;
                if (entry.rgba.size() != static_cast<size_t>(kPortraitByteSize)) {
                    entry.pending_upload = false;
                    entry.rgba.clear();
                    continue;
                }

                // Prefer an empty tile; otherwise recycle the least-recently-used tile idle for >= 6 frames.
                int32_t chosen = -1;
                uint64_t best_frame = UINT64_MAX;
                for (uint32_t si = 0; si < kPortraitAtlasSlots; ++si) {
                    if (atlas_slots_[si].owner_key.empty()) {
                        chosen = static_cast<int32_t>(si);
                        break;
                    }
                    if (cur_frame >= atlas_slots_[si].last_used_frame + 6u &&
                        atlas_slots_[si].last_used_frame < best_frame) {
                        best_frame = atlas_slots_[si].last_used_frame;
                        chosen = static_cast<int32_t>(si);
                    }
                }
                if (chosen < 0) break; // All 256 tiles were actively drawn in the last 6 frames; retry next frame.

                auto& slot_rec = atlas_slots_[static_cast<uint32_t>(chosen)];
                if (!slot_rec.owner_key.empty()) {
                    auto old_it = portraits_.find(slot_rec.owner_key);
                    if (old_it != portraits_.end() && old_it->second.atlas_slot == chosen) {
                        old_it->second.atlas_slot = -1;
                        old_it->second.disk_checked = false;
                        old_it->second.bake_queued = false;
                    }
                }
                slot_rec.owner_key = k;
                slot_rec.last_used_frame = cur_frame;

                const VkDeviceSize off = ring_base + static_cast<VkDeviceSize>(job_count) * kPortraitByteSize;
                std::memcpy(dst_base + off, entry.rgba.data(), static_cast<size_t>(kPortraitByteSize));
                entry.atlas_slot = chosen;
                entry.pending_upload = false;
                entry.rgba.clear();
                entry.rgba.shrink_to_fit();

                jobs[job_count++] = {static_cast<uint32_t>(chosen), off};
            }
        }

        if (job_count == 0) return;
        dev.flush_buffer(portrait_upload_buf_);

        img_barrier(cb, portrait_atlas_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

        for (uint32_t ji = 0; ji < job_count; ++ji) {
            const uint32_t col = jobs[ji].atlas_slot % kPortraitAtlasCols;
            const uint32_t row = jobs[ji].atlas_slot / kPortraitAtlasCols;
            VkBufferImageCopy reg = {};
            reg.bufferOffset = jobs[ji].src_offset;
            reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            reg.imageOffset = {static_cast<int32_t>(col * kPortraitDim), static_cast<int32_t>(row * kPortraitDim), 0};
            reg.imageExtent = {kPortraitDim, kPortraitDim, 1};
            vkCmdCopyBufferToImage(cb, portrait_upload_buf_.buffer, portrait_atlas_.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
        }

        img_barrier(cb, portrait_atlas_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    void record_passes(VkCommandBuffer cb, uint32_t ubo_slot, uint32_t ubo_off, GpuBundle* active,
                       const Mat4& main_xform, const std::array<Mat4, 2>& attach_xforms,
                       const std::array<bool, 2>& attach_visible, Vec3 foot_delta, bool subject_only) {
        // Shadow Pass: lightweight 1024x1024 key-light depth map (only runs on dirty frames -> 0.00 ms when static)
        if (active && shadow_depth_) {
            img_barrier(cb, shadow_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo sda = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            sda.imageView = shadow_depth_.view;
            sda.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            sda.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            sda.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            sda.clearValue.depthStencil = {1.0f, 0};
            VkRenderingInfo sri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
            sri.renderArea = {{0, 0}, {kShadowDim, kShadowDim}};
            sri.layerCount = 1;
            sri.pDepthAttachment = &sda;
            vkCmdBeginRendering(cb, &sri);
            VkViewport svp = {0.f, 0.f, static_cast<float>(kShadowDim), static_cast<float>(kShadowDim), 0.f, 1.f};
            VkRect2D ssc = {{0, 0}, {kShadowDim, kShadowDim}};
            vkCmdSetViewport(cb, 0, 1, &svp);
            vkCmdSetScissor(cb, 0, 1, &ssc);
            draw_shadow_part(cb, active->main_part, main_xform, ubo_off, ubo_slot);
            for (size_t ai = 0; ai < 2u; ++ai) {
                if (attach_visible[ai]) {
                    draw_shadow_part(cb, active->attaches[ai].part, attach_xforms[ai], ubo_off, ubo_slot);
                }
            }
            vkCmdEndRendering(cb);
            img_barrier(cb, shadow_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }

        const bool use_msaa = (msaa_samples_ > VK_SAMPLE_COUNT_1_BIT && rt_msaa_color_);
        if (use_msaa) {
            img_barrier(cb, rt_msaa_color_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        img_barrier(cb, rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    rt_in_read_layout_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    rt_in_read_layout_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    rt_in_read_layout_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        img_barrier(cb, rt_depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

        VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if (use_msaa) {
            ca.imageView = rt_msaa_color_.view;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            ca.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            ca.resolveImageView = rt_color_.view;
            ca.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        } else {
            ca.imageView = rt_color_.view;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        ca.clearValue.color = {{0.03f, 0.06f, 0.09f, 1.0f}};
        if (subject_only) ca.clearValue.color = {{0.f, 0.f, 0.f, 0.f}};

        VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        da.imageView = rt_depth_.view;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        da.clearValue.depthStencil = {1.0f, 0};

        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, {kViewportW, kViewportH}};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ca;
        ri.pDepthAttachment = &da;

        vkCmdBeginRendering(cb, &ri);
        VkViewport vp = {0.f, 0.f, static_cast<float>(kViewportW), static_cast<float>(kViewportH), 0.f, 1.f};
        VkRect2D sc = {{0, 0}, {kViewportW, kViewportH}};
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &sc);

        // Pass 0: Theme-aware procedural studio backdrop
        if (!subject_only && pipe_bg_ && stage_ds_) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_bg_);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, bg_pipe_layout_, 0, 1,
                                    &stage_ds_, 1, &ubo_off);
            vkCmdDraw(cb, 3, 1, 0, 0);
        }

        if (active) {
            auto draw_pass = [&](uint8_t pass_mode) {
                draw_gpu_part(cb, active->main_part, main_xform, ubo_off, ubo_slot, false, pass_mode);
                for (size_t ai = 0; ai < 2u; ++ai) {
                    if (attach_visible[ai]) {
                        draw_gpu_part(cb, active->attaches[ai].part, attach_xforms[ai],
                                      ubo_off, ubo_slot, false, pass_mode);
                    }
                }
            };
            // Pass 1: Opaque + Alpha-Test geometry (GGX PBR + SPM + GLO)
            draw_pass(0);
            // Pass 1.5: Theme-aware 3D Studio Pedestal + Live Contact Shadow (depth-tested against opaque feet)
            if (!subject_only) draw_studio_stage(cb, *active, ubo_off, foot_delta);
            // Pass 2: Standard translucent geometry
            draw_pass(1);
            // Pass 3: Additive VFX / aura geometry
            draw_pass(2);
        }
        vkCmdEndRendering(cb);

        img_barrier(cb, rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        rt_in_read_layout_ = true;
    }
};
