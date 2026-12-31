#include "shader_info.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#if !defined(_LIBCPP_VERSION)
#include <execution>
#endif
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

#include <tracy/Tracy.hpp>

namespace aurora::gx {
// TODO: remove, just for testing
bool enableLodBias = true;

namespace {
Module Log("aurora::gx");

bool is_alpha_bump_channel(GXChannelID id) { return id == GX_ALPHA_BUMP || id == GX_ALPHA_BUMPN; }

bool sampled_color_channel(GXChannelID id, size_t& out) {
  switch (id) {
  case GX_COLOR0:
  case GX_ALPHA0:
  case GX_COLOR0A0:
    out = 0;
    return true;
  case GX_COLOR1:
  case GX_ALPHA1:
  case GX_COLOR1A1:
    out = 1;
    return true;
  default:
    return false;
  }
}

Fog fog_uniform() {
  const auto& state = g_gxState.fog;
  Fog fog{
      .color = state.color,
      .a = state.aRaw,
      .b = static_cast<float>(state.bMagnitude),
      .c = state.c,
      .pad = static_cast<float>(state.bShift),
  };

  const u32 rangeBase = g_gxState.fogRange[0];
  const bool rangeEnabled = (rangeBase & (1u << 10)) != 0;
  float rangeWidth = std::abs(g_gxState.xfViewport[0]) * 2.0f;
  if (rangeWidth <= 0.0f) {
    rangeWidth = 1.0f;
  }
  const int rangeCenter = static_cast<int>(rangeBase & 0x3ffu) - 342;
  if (rangeEnabled) {
    // TEMP (ViiSports Table Tennis grass): range-adjusted fog reads the fragment's x against the game viewport
    // width, which the wider eye targets do not share. Logged once to see whether WSR uses it.
    static bool s_rangeLogged = false;
    if (!s_rangeLogged) {
      s_rangeLogged = true;
      Log.info("[wsr-vr] fog range adjust in use: base=0x{:X} width={}", rangeBase, rangeWidth);
    }
  }
  const float screenSpaceCenter = rangeEnabled ? ((static_cast<float>(rangeCenter) / rangeWidth) * 2.0f) - 1.0f : 0.0f;
  fog.rangeBase = {screenSpaceCenter, rangeEnabled ? rangeWidth : 1.0f, 0.0f, 0.0f};

  std::array<float, 12> rangeK{};
  size_t kIndex = 0;
  for (size_t i = 1; i < g_gxState.fogRange.size(); ++i) {
    const u32 packed = g_gxState.fogRange[i];
    rangeK[kIndex++] = static_cast<float>((packed >> 12) & 0xfffu) / 64.0f;
    rangeK[kIndex++] = static_cast<float>(packed & 0xfffu) / 64.0f;
  }
  rangeK[10] = rangeK[9];
  rangeK[11] = rangeK[9];
  for (size_t i = 0; i < fog.rangeK.size(); ++i) {
    fog.rangeK[i] = {rangeK[i * 4 + 0], rangeK[i * 4 + 1], rangeK[i * 4 + 2], rangeK[i * 4 + 3]};
  }
  return fog;
}

float sanitize_light_dir_component(float value) noexcept {
  u32 bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  if ((bits & 0x7f800000u) != 0x7f800000u) {
    return value;
  }
  if ((bits & 0x007fffffu) != 0) {
    return 0.0f;
  }
  return (bits & 0x80000000u) != 0 ? -1.0f : 1.0f;
}
} // namespace

Light prepare_shader_light(Light light) noexcept {
  if (std::fabs(light.distAtt[0]) < 0.00001f && std::fabs(light.distAtt[1]) < 0.00001f &&
      std::fabs(light.distAtt[2]) < 0.00001f) {
    light.distAtt[0] = 0.00001f;
  }

  const double normSq = static_cast<double>(light.dir[0]) * static_cast<double>(light.dir[0]) +
                        static_cast<double>(light.dir[1]) * static_cast<double>(light.dir[1]) +
                        static_cast<double>(light.dir[2]) * static_cast<double>(light.dir[2]);
  if (normSq == 0.0) {
    light.dir[0] = 0.0f;
    light.dir[1] = 0.0f;
    light.dir[2] = 0.0f;
    return light;
  }
  const double invNorm = 1.0 / std::sqrt(normSq);
  // Aurora is built with fast-math, under which std::isnan/std::isinf may be optimized away.
  light.dir[0] = sanitize_light_dir_component(static_cast<float>(light.dir[0] * invNorm));
  light.dir[1] = sanitize_light_dir_component(static_cast<float>(light.dir[1] * invNorm));
  light.dir[2] = sanitize_light_dir_component(static_cast<float>(light.dir[2] * invNorm));
  return light;
}

namespace {
Vec4<float> texture_size_bias(const gfx::TextureBind& tex) {
  auto width = static_cast<float>(tex.texObj.width());
  auto height = static_cast<float>(tex.texObj.height());
  const auto vpBias =
      enableLodBias && tex.ref && tex.ref->hasArbitraryMips
          ? log2(std::min(g_gxState.renderViewport.width / std::max(g_gxState.logicalViewport.width, 1.f),
                          g_gxState.renderViewport.height / std::max(g_gxState.logicalViewport.height, 1.f)))
          : 0.f;
  return {width, height, tex.texObj.lod_bias() + vpBias, 0.0f};
}

Vec4<float> texcoord_scale(const TexCoordScale& scale) {
  return {static_cast<float>(scale.scaleS) + 1.0f, static_cast<float>(scale.scaleT) + 1.0f, scale.biasS ? 1.0f : 0.0f,
          scale.biasT ? 1.0f : 0.0f};
}

void mark_texture_sample(const TevStageTextureDependency& dependency, ShaderInfo& info) {
  if (!dependency.canSampleTexture) {
    return;
  }
  info.sampledTexCoords.set(static_cast<size_t>(dependency.texCoordId));
  info.sampledTextures.set(static_cast<size_t>(dependency.texMapId));
}

void mark_tev_reg_read(GXTevRegID reg, bool alpha, ShaderInfo& info) {
  auto& writes = alpha ? info.writesTevRegAlpha : info.writesTevRegRgb;
  auto& loads = alpha ? info.loadsTevRegAlpha : info.loadsTevRegRgb;
  if (!writes.test(reg)) {
    loads.set(reg);
  }
}

void color_arg_reg_info(GXTevColorArg arg, const TevStage& stage, const TevStageTextureDependency& textureDependency,
                        ShaderInfo& info) {
  switch (arg) {
  case GX_CC_CPREV:
    mark_tev_reg_read(GX_TEVPREV, false, info);
    break;
  case GX_CC_APREV:
    mark_tev_reg_read(GX_TEVPREV, true, info);
    break;
  case GX_CC_C0:
    mark_tev_reg_read(GX_TEVREG0, false, info);
    break;
  case GX_CC_A0:
    mark_tev_reg_read(GX_TEVREG0, true, info);
    break;
  case GX_CC_C1:
    mark_tev_reg_read(GX_TEVREG1, false, info);
    break;
  case GX_CC_A1:
    mark_tev_reg_read(GX_TEVREG1, true, info);
    break;
  case GX_CC_C2:
    mark_tev_reg_read(GX_TEVREG2, false, info);
    break;
  case GX_CC_A2:
    mark_tev_reg_read(GX_TEVREG2, true, info);
    break;
  case GX_CC_TEXC:
  case GX_CC_TEXA:
    mark_texture_sample(textureDependency, info);
    break;
  case GX_CC_RASC:
  case GX_CC_RASA:
    if (stage.channelId != GX_COLOR_NULL && stage.channelId != GX_COLOR_ZERO &&
        !is_alpha_bump_channel(stage.channelId)) {
      size_t channel = 0;
      if (sampled_color_channel(stage.channelId, channel)) {
        info.sampledColorChannels.set(channel);
      }
    }
    break;
  case GX_CC_KONST:
    switch (stage.kcSel) {
    case GX_TEV_KCSEL_K0:
    case GX_TEV_KCSEL_K0_R:
    case GX_TEV_KCSEL_K0_G:
    case GX_TEV_KCSEL_K0_B:
    case GX_TEV_KCSEL_K0_A:
      info.sampledKColors.set(0);
      break;
    case GX_TEV_KCSEL_K1:
    case GX_TEV_KCSEL_K1_R:
    case GX_TEV_KCSEL_K1_G:
    case GX_TEV_KCSEL_K1_B:
    case GX_TEV_KCSEL_K1_A:
      info.sampledKColors.set(1);
      break;
    case GX_TEV_KCSEL_K2:
    case GX_TEV_KCSEL_K2_R:
    case GX_TEV_KCSEL_K2_G:
    case GX_TEV_KCSEL_K2_B:
    case GX_TEV_KCSEL_K2_A:
      info.sampledKColors.set(2);
      break;
    case GX_TEV_KCSEL_K3:
    case GX_TEV_KCSEL_K3_R:
    case GX_TEV_KCSEL_K3_G:
    case GX_TEV_KCSEL_K3_B:
    case GX_TEV_KCSEL_K3_A:
      info.sampledKColors.set(3);
      break;
    default:
      break;
    }
    break;
  default:
    break;
  }
}

void alpha_arg_reg_info(GXTevAlphaArg arg, const TevStage& stage, const TevStageTextureDependency& textureDependency,
                        ShaderInfo& info) {
  switch (arg) {
  case GX_CA_APREV:
    mark_tev_reg_read(GX_TEVPREV, true, info);
    break;
  case GX_CA_A0:
    mark_tev_reg_read(GX_TEVREG0, true, info);
    break;
  case GX_CA_A1:
    mark_tev_reg_read(GX_TEVREG1, true, info);
    break;
  case GX_CA_A2:
    mark_tev_reg_read(GX_TEVREG2, true, info);
    break;
  case GX_CA_TEXA:
    mark_texture_sample(textureDependency, info);
    break;
  case GX_CA_RASA:
    if (stage.channelId != GX_COLOR_NULL && stage.channelId != GX_COLOR_ZERO &&
        !is_alpha_bump_channel(stage.channelId)) {
      size_t channel = 0;
      if (sampled_color_channel(stage.channelId, channel)) {
        info.sampledColorChannels.set(channel);
      }
    }
    break;
  case GX_CA_KONST:
    switch (stage.kaSel) {
    case GX_TEV_KASEL_K0_R:
    case GX_TEV_KASEL_K0_G:
    case GX_TEV_KASEL_K0_B:
    case GX_TEV_KASEL_K0_A:
      info.sampledKColors.set(0);
      break;
    case GX_TEV_KASEL_K1_R:
    case GX_TEV_KASEL_K1_G:
    case GX_TEV_KASEL_K1_B:
    case GX_TEV_KASEL_K1_A:
      info.sampledKColors.set(1);
      break;
    case GX_TEV_KASEL_K2_R:
    case GX_TEV_KASEL_K2_G:
    case GX_TEV_KASEL_K2_B:
    case GX_TEV_KASEL_K2_A:
      info.sampledKColors.set(2);
      break;
    case GX_TEV_KASEL_K3_R:
    case GX_TEV_KASEL_K3_G:
    case GX_TEV_KASEL_K3_B:
    case GX_TEV_KASEL_K3_A:
      info.sampledKColors.set(3);
      break;
    default:
      break;
    }
    break;
  default:
    break;
  }
}
} // namespace

ShaderInfo build_shader_info(const ShaderConfig& config) noexcept {
  ZoneScoped;

  ShaderInfo info{
      // vtx_start, current_pnmtx, render/logical viewport size, depth range,
      // array_start, proj
      .uniformSize = 4 + 4 + 8 + 8 + 8 + 48 + 64,
  };

  if (config.lineMode != 0) {
    info.uniformSize += 4 + 4 + 4 + 4; // line_width, line_aspect_y, line_tex_offset, line_texcoord_mask
    info.lineMode = config.lineMode;
  }

  for (int attr = 0; attr < config.attrs.size(); attr++) {
    const auto attrType = config.attrs[attr].attrType;
    if ((attr == GX_VA_PNMTXIDX || (attr >= GX_VA_TEX0MTXIDX && attr <= GX_VA_TEX7MTXIDX)) && attrType == GX_DIRECT) {
      info.indexAttr.set(attr);
    } else if (attrType == GX_INDEX8 || attrType == GX_INDEX16) {
      info.indexAttr.set(attr);
    }
  }

  for (int i = 0; i < config.tevStageCount; ++i) {
    const auto& stage = config.tevStages[i];
    const auto textureDependency = tev_stage_texture_dependency(config, static_cast<u32>(i));
    // Color pass
    color_arg_reg_info(stage.colorPass.a, stage, textureDependency, info);
    color_arg_reg_info(stage.colorPass.b, stage, textureDependency, info);
    color_arg_reg_info(stage.colorPass.c, stage, textureDependency, info);
    color_arg_reg_info(stage.colorPass.d, stage, textureDependency, info);
    info.writesTevRegRgb.set(stage.colorOp.outReg);

    // Alpha pass
    alpha_arg_reg_info(stage.alphaPass.a, stage, textureDependency, info);
    alpha_arg_reg_info(stage.alphaPass.b, stage, textureDependency, info);
    alpha_arg_reg_info(stage.alphaPass.c, stage, textureDependency, info);
    alpha_arg_reg_info(stage.alphaPass.d, stage, textureDependency, info);
    info.writesTevRegAlpha.set(stage.alphaOp.outReg);
  }
  if (const int zTexStage = tev_z_texture_stage(config); zTexStage >= 0) {
    mark_texture_sample(tev_stage_texture_dependency(config, static_cast<u32>(zTexStage)), info);
  }
  for (int i = 0; i < config.tevStageCount; ++i) {
    const auto& stage = config.tevStages[i];
    const auto textureDependency = tev_stage_texture_dependency(config, static_cast<u32>(i));

    // Coordinate state is independent of whether this stage has an enabled texture map.
    if (textureDependency.needsFixedTexcoordState && textureDependency.texCoordId >= 0) {
      info.sampledTexCoords.set(static_cast<size_t>(textureDependency.texCoordId));
    }

    // Skip if not enabled
    if (stage.indTexStage >= config.numIndStages) {
      continue;
    }
    const bool usesIndStage = stage.indTexMtxId != GX_ITM_OFF || is_alpha_bump_channel(stage.channelId);
    if (!usesIndStage) {
      continue;
    }
    info.usedIndStages.set(stage.indTexStage);
    const auto& indStage = config.indStages[stage.indTexStage];
    if (indStage.texMapId < MaxTextures) {
      info.sampledTextures.set(indStage.texMapId);
      info.sampledIndTextures.set(indStage.texMapId);
    }
    const int effectiveIndTexCoord = tev_effective_texcoord(config, indStage.texCoordId);
    if (effectiveIndTexCoord >= 0) {
      info.sampledTexCoords.set(static_cast<size_t>(effectiveIndTexCoord));
    }
    // Track which indirect matrix is used
    if (stage.indTexMtxId >= GX_ITM_0 && stage.indTexMtxId <= GX_ITM_2) {
      info.usedIndTexMtxs.set(stage.indTexMtxId - GX_ITM_0);
    } else if (stage.indTexMtxId >= GX_ITM_S0 && stage.indTexMtxId <= GX_ITM_S2) {
      info.usedIndTexMtxs.set(stage.indTexMtxId - GX_ITM_S0);
    } else if (stage.indTexMtxId >= GX_ITM_T0 && stage.indTexMtxId <= GX_ITM_T2) {
      info.usedIndTexMtxs.set(stage.indTexMtxId - GX_ITM_T0);
    }
  }

  const auto loadsTevRegs = info.loadsTevRegRgb | info.loadsTevRegAlpha;
  info.uniformSize += loadsTevRegs.count() * sizeof(Vec4<float>);
  for (int i = 0; i < info.sampledColorChannels.size(); ++i) {
    if (info.sampledColorChannels.test(i)) {
      const auto& cc = config.colorChannels[i];
      const auto& cca = config.colorChannels[i + GX_ALPHA0];
      if (cc.lightingEnabled || cca.lightingEnabled) {
        info.lightingEnabled = true;
      }
    }
  }
  if (info.lightingEnabled) {
    // Lights + light state for all channels
    info.uniformSize += 16 + sizeof(Light) * GX::MaxLights;
  }
  for (int i = 0; i < info.sampledColorChannels.size(); ++i) {
    if (info.sampledColorChannels.test(i)) {
      const auto& cc = config.colorChannels[i];
      if (cc.lightingEnabled && cc.ambSrc == GX_SRC_REG) {
        info.uniformSize += sizeof(Vec4<float>);
      }
      if (cc.matSrc == GX_SRC_REG) {
        info.uniformSize += sizeof(Vec4<float>);
      }
      const auto& cca = config.colorChannels[i + GX_ALPHA0];
      if (cca.lightingEnabled && cca.ambSrc == GX_SRC_REG) {
        info.uniformSize += sizeof(Vec4<float>);
      }
      if (cca.matSrc == GX_SRC_REG) {
        info.uniformSize += sizeof(Vec4<float>);
      }
    }
  }
  info.uniformSize += info.sampledKColors.count() * sizeof(Vec4<float>);
  for (int i = 0; i < info.sampledTexCoords.size(); ++i) {
    if (!info.sampledTexCoords.test(i)) {
      continue;
    }
    const auto& tcg = config.tcgs[i];
    if (config.dualTexEnabled && tcg.postMtx != GX_PTIDENTITY) {
      u32 postMtxIdx = (tcg.postMtx - GX_PTTEXMTX0) / 3;
      info.usesPTTexMtx.set(postMtxIdx);
    }
  }
  if (info.usesPTTexMtx.any())
    info.uniformSize += sizeof(Mat3x4<float>) * MaxPTTexMtx;

  // Resolve the matrix slots this shader can read.
  {
    auto& layout = info.matrixLayout;
    layout.postexRemap.fill(UniformMatrixLayout::kAbsent);

    const bool dynamicPnMtx = config.attrs[GX_VA_PNMTXIDX].attrType != GX_NONE;
    bool dynamicTexMtx = false;
    std::bitset<MaxPostexMtx> literalSlots;
    for (size_t i = 0; i < info.sampledTexCoords.size(); ++i) {
      if (!info.sampledTexCoords.test(i)) {
        continue;
      }
      const auto& tcg = config.tcgs[i];
      if (tcg.type != GX_TG_MTX2x4 && tcg.type != GX_TG_MTX3x4) {
        continue;
      }
      if (info.indexAttr.test(GX_VA_TEX0MTXIDX + i)) {
        // A per-vertex texture matrix index addresses raw matrix memory and can name any row, including the position
        // rows.
        dynamicTexMtx = true;
        continue;
      }
      if (tcg.mtx == GX_IDENTITY) {
        continue;
      }
      const u32 slot = static_cast<u32>(tcg.mtx) / 3;
      if (slot >= MaxPostexMtx) {
        // Out of range for the shader array; preserve the uncompacted layout rather than inventing a different (still
        // invalid) index.
        dynamicTexMtx = true;
        continue;
      }
      literalSlots.set(slot);
    }

    // At most MaxPostexMtx entries can ever be pushed: the absolute layout pushes the ten position slots plus at most
    // ten texture slots, and the compacted layout pushes the current matrix plus at most one literal slot per texgen.
    const auto pushPostex = [&](u8 slot) {
      CHECK(layout.postexCount < layout.postexSlots.size(), "postex matrix layout overflow");
      layout.postexSlots[layout.postexCount++] = slot;
    };
    const auto pushNrm = [&](u8 slot) {
      CHECK(layout.nrmCount < layout.nrmSlots.size(), "normal matrix layout overflow");
      layout.nrmSlots[layout.nrmCount++] = slot;
    };

    layout.absolutePosRegion = dynamicPnMtx || dynamicTexMtx;
    if (!layout.absolutePosRegion) {
      // Compact slot 0 always holds the matrix selected by the current matrix index; build_uniform writes 0 into
      // `current_pnmtx` to match.
      pushPostex(UniformMatrixLayout::kCurrentPnMtx);
      pushNrm(UniformMatrixLayout::kCurrentPnMtx);
    }
    for (u32 slot = 0; slot < MaxPnMtx; ++slot) {
      if (!layout.absolutePosRegion && !literalSlots.test(slot)) {
        continue;
      }
      layout.postexRemap[slot] = layout.postexCount;
      pushPostex(static_cast<u8>(slot));
      if (layout.absolutePosRegion) {
        // The normal array is indexed by the same expression as the position array, so its compact indices have to line
        // up with the position slots.
        pushNrm(static_cast<u8>(slot));
      }
    }
    for (u32 slot = MaxPnMtx; slot < MaxPostexMtx; ++slot) {
      if (!dynamicTexMtx && !literalSlots.test(slot)) {
        continue;
      }
      layout.postexRemap[slot] = layout.postexCount;
      pushPostex(static_cast<u8>(slot));
    }
    // Environment-mapped texgens (normal source through a literal matrix). WSR's car paint loads
    // MTX34ToMTX33(view * instance) as its texture matrix per car (RP instancer 0x802AE244 -> 0x8017F1F0).
    for (size_t i = 0; i < info.sampledTexCoords.size(); ++i) {
      if (!info.sampledTexCoords.test(i)) {
        continue;
      }
      const auto& tcg = config.tcgs[i];
      if (tcg.src != GX_TG_NRM || (tcg.type != GX_TG_MTX2x4 && tcg.type != GX_TG_MTX3x4) ||
          tcg.mtx == GX_IDENTITY || info.indexAttr.test(GX_VA_TEX0MTXIDX + i)) {
        continue;
      }
      const u32 slot = static_cast<u32>(tcg.mtx) / 3;
      if (slot < MaxPostexMtx && layout.postexRemap[slot] != UniformMatrixLayout::kAbsent &&
          layout.postexRemap[slot] < 32) {
        layout.normalTexgenMask |= 1u << layout.postexRemap[slot];
      }
    }
    // Absolute layout: texgens reading a position row see the eye-transformed matrix (UniformMatrixLayout::
    // eyePostMtxMask). ViiSports Table Tennis grass (user 2026-12-17: dark area round the near end of the table
    // that flickers bright; the field's draws sample the per-frame 128x128 light/shadow bakes).
    if (layout.absolutePosRegion) {
      uint32_t eyePost = 0;
      uint32_t otherPost = 0;
      for (size_t i = 0; i < info.sampledTexCoords.size(); ++i) {
        if (!info.sampledTexCoords.test(i)) {
          continue;
        }
        const auto& tcg = config.tcgs[i];
        const bool hasPost = config.dualTexEnabled && tcg.postMtx != GX_PTIDENTITY;
        const u32 postIdx = hasPost ? static_cast<u32>(tcg.postMtx - GX_PTTEXMTX0) / 3 : 0u;
        bool readsPosRow = false;
        if (tcg.type == GX_TG_MTX2x4 || tcg.type == GX_TG_MTX3x4) {
          if (info.indexAttr.test(GX_VA_TEX0MTXIDX + i)) {
            readsPosRow = true;
          } else if (tcg.mtx != GX_IDENTITY && static_cast<u32>(tcg.mtx) / 3 < MaxPnMtx) {
            readsPosRow = true;
          }
        }
        if (readsPosRow && tcg.src == GX_TG_POS && tcg.type == GX_TG_MTX3x4 && hasPost && !tcg.normalize &&
            postIdx < 32u) {
          eyePost |= 1u << postIdx;
        } else {
          if (readsPosRow && (tcg.src == GX_TG_POS)) {
            layout.eyeTexgenUncorrectedMask |= 1u << i;
          }
          if (hasPost && postIdx < 32u) {
            otherPost |= 1u << postIdx;
          }
        }
      }
      layout.eyePostMtxMask = eyePost & ~otherPost;
      if ((eyePost & otherPost) != 0u) {
        layout.eyeTexgenUncorrectedMask |= 1u << 31;
      }
    }
    // `postex_mtx[in_pnmtxidx]` and `nrm_mtx[in_pnmtxidx]` are emitted unconditionally, so neither array can ever be
    // empty.
    info.uniformSize += sizeof(Mat3x4<float>) * (layout.postexCount + layout.nrmCount);
  }
  if (config.fogType != GX_FOG_NONE) {
    info.usesFog = true;
    info.uniformSize += sizeof(Fog);
  }
  if (info.usedIndTexMtxs.any()) {
    info.uniformSize += MaxIndTexMtxs * 2 * sizeof(Vec4<s32>);
  }
  info.uniformSize += info.sampledTexCoords.count() * sizeof(Vec4<float>);
  info.uniformSize += info.sampledTextures.count() * sizeof(Vec4<float>);
  info.uniformSize = gfx::align_uniform(info.uniformSize);
  if (info.uniformSize > MaxUniformSize) {
    Log.fatal("Uniform size exceeds maximum: {} > {}", info.uniformSize, MaxUniformSize);
  }
  return info;
}

static f32 tex_offset(GXTexOffset offs) noexcept {
  switch (offs) {
    DEFAULT_FATAL("invalid tex offset {}", underlying(offs));
  case GX_TO_ZERO:
    return 0.f;
  case GX_TO_SIXTEENTH:
    return 1.f / 16.f;
  case GX_TO_EIGHTH:
    return 1.f / 8.f;
  case GX_TO_FOURTH:
    return 1.f / 4.f;
  case GX_TO_HALF:
    return 1.f / 2.f;
  case GX_TO_ONE:
    return 1.f;
  }
}

static u32 point_texcoord_mask() noexcept {
  u32 mask = 0;
  for (int i = 0; i < MaxTexCoord; ++i) {
    if (g_gxState.texCoordScales[i].pointOffset) {
      mask |= 1 << i;
    }
  }
  return mask;
}

static u32 line_texcoord_mask() noexcept {
  u32 mask = 0;
  for (int i = 0; i < MaxTexCoord; ++i) {
    if (g_gxState.texCoordScales[i].lineOffset) {
      mask |= 1 << i;
    }
  }
  return mask;
}

namespace {
// GX's fixed EFB workspace, the reference the effect-buffer test below reduces
// against.
constexpr u16 kEfbWidth = 640;
constexpr u16 kEfbHeight = 528;

// Largest possible staged prefix: scalar head (80) + line/point block (16) + projection matrix + every matrix the
// uncompacted layout can hold.
constexpr size_t kStagedUniformBytes = 96 + sizeof(Mat4x4<float>) + sizeof(Mat3x4<float>) * (MaxPostexMtx + MaxPnMtx);

// The host viewport always receives the normalized GX depth window (render_pass_impl clamps to minDepth <= maxDepth).
//
// Folds the near/far depth correction the vertex shader used to apply per-vertex directly into the
// projection matrix instead (matching upstream aurora commit 1dde08fa, "Move depth correction to
// projection matrix") - valid because the correction is a linear combination of the z/w rows, so
// applying it once here to the row is equivalent to applying it once per-vertex to the dot product,
// and it must be applied exactly once: doing it here AND in the shader (the previous bug) canceled
// the negation out for `flip`, silently making "reversed" Z behave identically to forward Z.
// `flip` decides which of the two single-application forms this draw needs: true bakes in the
// reversed-Z inversion (z' = -z), false bakes in the forward-Z near/far combination (z' = z + w) -
// exactly one always applies, never both, and never neither.
static Mat4x4<float> effective_projection() noexcept {
  const auto& vp = g_gxState.renderViewport;
  const bool flip = (vp.znear <= vp.zfar) == UseReversedZ;
  Mat4x4<float> proj = g_gxState.proj;
  for (size_t i = 0; i < 4; ++i) {
    proj.m2.m[i] = flip ? -proj.m2.m[i] : (proj.m2.m[i] + proj.m3.m[i]);
  }
  return proj;
}
} // namespace

UniformRanges build_uniform(const ShaderInfo& info, u32 vtxStart, const BindGroupRanges& ranges,
                            const FrameInterpolationDrawIdentity& drawIdentity, bool perspective,
                            uint16_t usedPnMtxMask, DrawVertexMotion vertexMotion,
                            const DrawVertexShape& vertexShape) noexcept {
  ZoneScoped;

  auto [buf, range] = gfx::map_uniform(info.uniformSize);

  const auto& layout = info.matrixLayout;
  // `postex_mtx[current_pnmtx]` indexes raw matrix memory, so a current-matrix index of 10 or more selects a texture
  // matrix; the normal array only covers the position rows and clamps.
  const u32 currentPostexSlot = std::min<u32>(g_gxState.currentPnMtx, MaxPostexMtx - 1);
  const u32 currentNrmSlot = std::min<u32>(g_gxState.currentPnMtx, MaxPnMtx - 1);

  // The mapped uniform range lives in write-combine memory, which wants long sequential stores.
  alignas(16) std::array<uint8_t, kStagedUniformBytes> staged;
  size_t stagedSize = 0;
  const auto stage = [&](const void* data, size_t size) noexcept {
    std::memcpy(staged.data() + stagedSize, data, size);
    stagedSize += size;
  };
  const auto stage_u32 = [&](u32 value) noexcept { stage(&value, sizeof(value)); };
  const auto stage_f32 = [&](f32 value) noexcept { stage(&value, sizeof(value)); };

  const Mat4x4<float> effectiveProj = effective_projection();
  const auto& viewport = g_gxState.renderViewport;
  // The host depth window this draw's viewport applies. Must stay byte-for-byte the same mapping as
  // the SetViewport remap in gfx/common.cpp, because the exact-screen-depth path writes frag_depth
  // directly and has to reproduce the window the fixed viewport transform would have applied. Under
  // UseReversedZ the guest's GX-distance (near, far) pair is remapped through 1-x, then ordered and
  // clamped for the [0,1] host range. A full guest window lands on [0,1] either way; a *restricted*
  // one (how the game forces an element to draw in front of everything) is the case that differs,
  // and those restricted windows are 2D/HUD draws - exactly the ones the VR virtual screen carries.
  const float remappedNear = UseReversedZ ? 1.0f - viewport.zfar : viewport.znear;
  const float remappedFar = UseReversedZ ? 1.0f - viewport.znear : viewport.zfar;
  const float depthNear = std::clamp(std::min(remappedNear, remappedFar), 0.0f, 1.0f);
  const float depthFar = std::clamp(std::max(remappedNear, remappedFar), 0.0f, 1.0f);

  stage_u32(vtxStart);
  // With a compacted position region the live matrix is uploaded to slot 0, so every `postex_mtx[in_pnmtxidx]` /
  // `nrm_mtx[in_pnmtxidx]` read has to resolve to 0 as well.
  stage_u32(layout.absolutePosRegion ? g_gxState.currentPnMtx : 0u);
  stage_f32(g_gxState.renderViewport.width);
  stage_f32(g_gxState.renderViewport.height);
  stage_f32(g_gxState.logicalViewport.width);
  stage_f32(g_gxState.logicalViewport.height);
  // Fragment-depth output bypasses the fixed viewport transform, so exact
  // screen depth applies that same clamped window explicitly.
  stage_f32(depthNear);
  stage_f32(depthFar - depthNear);
  for (const auto& vaRange : ranges.vaRanges) {
    stage_u32(vaRange.offset);
  }
  if (info.lineMode != 0) {
    if (info.lineMode == 3) { // GX_POINTS
      stage_f32(static_cast<f32>(g_gxState.pointSize) / 6.f);
      stage_f32(1.0f);
      stage_f32(tex_offset(g_gxState.pointTexOffset));
      stage_u32(point_texcoord_mask());
    } else { // GX_LINES / GX_LINESTRIP
      stage_f32(static_cast<f32>(g_gxState.lineWidth) / 6.f);
      stage_f32(g_gxState.lineHalfAspect ? 0.5f : 1.f);
      stage_f32(tex_offset(g_gxState.lineTexOffset));
      stage_u32(line_texcoord_mask());
    }
  }
  const size_t projectionOffset = stagedSize;
  stage(&effectiveProj, sizeof(effectiveProj));

  const size_t positionOffset = stagedSize;
  uint32_t positionMatrixMask = 0;
  uint32_t texgenMatrixMask = 0;
  for (u32 i = 0; i < layout.postexCount; ++i) {
    const u32 slot =
        layout.postexSlots[i] == UniformMatrixLayout::kCurrentPnMtx ? currentPostexSlot : layout.postexSlots[i];
    if (slot < MaxPnMtx) {
      positionMatrixMask |= 1u << i;
      // The compacted layout's vertex position reads only the current matrix; any other entry is a texgen's.
      if (!layout.absolutePosRegion && layout.postexSlots[i] != UniformMatrixLayout::kCurrentPnMtx) {
        texgenMatrixMask |= 1u << i;
      }
    }
    stage(slot < MaxPnMtx ? &g_gxState.pnMtx[slot].pos : &g_gxState.texMtxs[slot - MaxPnMtx], sizeof(Mat3x4<float>));
  }

  const size_t normalOffset = stagedSize;
  for (u32 i = 0; i < layout.nrmCount; ++i) {
    const u32 slot = layout.nrmSlots[i] == UniformMatrixLayout::kCurrentPnMtx ? currentNrmSlot : layout.nrmSlots[i];
    stage(&g_gxState.pnMtx[slot].nrm, sizeof(Mat3x4<float>));
  }
  buf.append(staged.data(), stagedSize);

  const auto loadsTevRegs = info.loadsTevRegRgb | info.loadsTevRegAlpha;
  for (int i = 0; i < loadsTevRegs.size(); ++i) {
    if (loadsTevRegs.test(i)) {
      buf.append(g_gxState.colorRegs[i]);
    }
  }
  size_t lightsOffset = 0;
  if (info.lightingEnabled) {
    // Sanitizing and normalizing light directions is substantially more expensive than copying the uniform data, while
    // lights normally remain unchanged across many draws.
    static_assert(sizeof(g_gxState.lights) == 80 * GX::MaxLights);
    if (g_gxState.preparedLightsDirty) {
      for (size_t i = 0; i < g_gxState.preparedLights.size(); ++i) {
        g_gxState.preparedLights[i] = prepare_shader_light(g_gxState.lights[i]);
      }
      g_gxState.preparedLightsDirty = false;
    }
    lightsOffset = buf.size();
    buf.append(g_gxState.preparedLights);
    // Light state for all channels
    for (int i = 0; i < 4; ++i) {
      buf.append<u32>(g_gxState.colorChannelState[i].lightMask.to_ulong());
    }
  }
  for (int i = 0; i < info.sampledColorChannels.size(); ++i) {
    if (!info.sampledColorChannels.test(i)) {
      continue;
    }
    const auto& ccc = g_gxState.colorChannelConfig[i];
    const auto& ccs = g_gxState.colorChannelState[i];
    if (ccc.lightingEnabled && ccc.ambSrc == GX_SRC_REG) {
      buf.append(ccs.ambColor);
    }
    if (ccc.matSrc == GX_SRC_REG) {
      buf.append(ccs.matColor);
    }
    const auto& ccca = g_gxState.colorChannelConfig[i + GX_ALPHA0];
    const auto& ccsa = g_gxState.colorChannelState[i + GX_ALPHA0];
    if (ccca.lightingEnabled && ccca.ambSrc == GX_SRC_REG) {
      buf.append(ccsa.ambColor);
    }
    if (ccca.matSrc == GX_SRC_REG) {
      buf.append(ccsa.matColor);
    }
  }
  for (int i = 0; i < info.sampledKColors.size(); ++i) {
    if (info.sampledKColors.test(i)) {
      buf.append(g_gxState.kcolors[i]);
    }
  }
  size_t postMtxOffset = 0;
  if (info.usesPTTexMtx.any()) {
    postMtxOffset = buf.size();
    for (int i = 0; i < info.usesPTTexMtx.size(); ++i) {
      buf.append(g_gxState.ptTexMtxs[i]);
    }
  }
  if (info.usesFog) {
    buf.append(fog_uniform());
  }
  if (info.usedIndTexMtxs.any()) {
    for (int i = 0; i < MaxIndTexMtxs; ++i) {
      const auto& mtx = g_gxState.indTexMtxs[i];
      buf.append(Vec4<s32>{indirect_matrix_mantissa(mtx.mtx.m0.x), indirect_matrix_mantissa(mtx.mtx.m0.y),
                           indirect_matrix_mantissa(mtx.mtx.m1.x), indirect_matrix_mantissa(mtx.mtx.m1.y)});
      buf.append(Vec4<s32>{indirect_matrix_mantissa(mtx.mtx.m2.x), indirect_matrix_mantissa(mtx.mtx.m2.y),
                           indirect_matrix_shift(mtx.scaleExp), 0});
    }
  }
  for (int i = 0; i < info.sampledTexCoords.size(); ++i) {
    if (info.sampledTexCoords.test(i)) {
      buf.append(texcoord_scale(g_gxState.texCoordScales[i]));
    }
  }
  // A freshly produced, downscaled EFB copy is an effect buffer by construction
  // (Mario Kart Wii's bloom chain reduces to 128x128 and 64x64), and a fresh
  // full-resolution one blended back in is a blur or haze pass. Older one-shot
  // copies are persistent game art (notably MKW's baked minimap), so they stay
  // eligible for the virtual screen even when small and alpha blended.
  bool samplesRecentEfbCopy = false;
  bool samplesReducedEfbCopy = false;
  const gfx::TextureRef* compositeDepthCopy = nullptr;
  const gfx::TextureRef* compositeColorCopy = nullptr;
  const u32 currentFrame = gfx::current_frame();
  for (int i = 0; i < info.sampledTextures.size(); ++i) {
    if (!info.sampledTextures.test(i)) {
      continue;
    }
    const auto& tex = get_texture(static_cast<GXTexMapID>(i));
    // CHECK(tex, "unbound texture {}", i);
    if (tex.ref && tex.ref->is_recent_efb_copy(currentFrame)) {
      samplesRecentEfbCopy = true;
      const bool reduced = tex.texObj.width() * 2 <= kEfbWidth || tex.texObj.height() * 2 <= kEfbHeight;
      samplesReducedEfbCopy = samplesReducedEfbCopy || reduced;
      if (!perspective && !reduced && is_depth_format(tex.texObj.format())) {
        compositeDepthCopy = tex.ref.get();
      } else if (!perspective && !reduced) {
        compositeColorCopy = tex.ref.get();
      }
    }
    buf.append(texture_size_bias(tex));
  }
  const bool blends = g_gxState.blendMode == GX_BM_BLEND || g_gxState.blendMode == GX_BM_SUBTRACT;
  // A texture-less draw whose blend factor reads destination alpha composes a colour with
  // alpha the frame's own draws left in the EFB: Mario Kart Wii's shadow volumes count their
  // coverage into the alpha plane with perspective draws, then one full-screen orthographic quad
  // darkens the image by destination alpha. That quad's output exists only in relation to the
  // framebuffer pixel under it, so it belongs to the rendered image, not the 2D layer: folded onto
  // the virtual screen it shades the screen's rectangle and nothing beyond it. Textured 2D
  // elements that blend with destination alpha (menu layouts) are left to the screen.
  const bool readsDstAlpha =
      info.sampledTextures.none() && g_gxState.blendMode == GX_BM_BLEND &&
      (g_gxState.blendFacSrc == GX_BL_DSTALPHA || g_gxState.blendFacSrc == GX_BL_INVDSTALPHA ||
       g_gxState.blendFacDst == GX_BL_DSTALPHA || g_gxState.blendFacDst == GX_BL_INVDSTALPHA);
  // An orthographic pass over a fresh copy inside a viewport that does not cover the frame is an
  // offscreen bake (MKW builds its object shadow map in a 440x440 corner of the EFB and copies
  // each stage back out), whatever it blends with; the displayed frame never shows it.
  const auto [fbWidth, fbHeight] = logical_fb_size();
  const auto& drawViewport = g_gxState.logicalViewport;
  const bool offscreenViewport = fbWidth > 0 && fbHeight > 0 &&
                                 (drawViewport.width < static_cast<float>(fbWidth) * 0.9f ||
                                  drawViewport.height < static_cast<float>(fbHeight) * 0.9f);

  const bool nativeEfbEffect =
      !perspective && (readsDstAlpha || (samplesRecentEfbCopy && (samplesReducedEfbCopy || blends || offscreenViewport)));
  // A single full-resolution colour copy laid over the whole frame by source alpha (see
  // UniformReplayLayout::compositeColorCopy). Bloom and blur sample reduced copies or add.
  const bool alphaOverColorCopy = compositeDepthCopy == nullptr && compositeColorCopy != nullptr &&
                                  !samplesReducedEfbCopy && !offscreenViewport &&
                                  g_gxState.blendMode == GX_BM_BLEND && g_gxState.blendFacSrc == GX_BL_SRCALPHA &&
                                  g_gxState.blendFacDst == GX_BL_INVSRCALPHA;
  if (!perspective && samplesRecentEfbCopy && gfx::frame_structure_dump_active()) {
    // TEMP (frame-structure dump): which fresh copies the orthographic draws of this frame sample.
    static uint32_t s_copySampleLogs = 0;
    if (s_copySampleLogs < 256u) {
      for (int i = 0; i < info.sampledTextures.size(); ++i) {
        if (!info.sampledTextures.test(i)) {
          continue;
        }
        const auto& tex = get_texture(static_cast<GXTexMapID>(i));
        if (!tex.ref || !tex.ref->is_recent_efb_copy(currentFrame)) {
          continue;
        }
        ++s_copySampleLogs;
        Log.info("[frame-structure]   ortho draw samples copy {} map={} {}x{} gxfmt={} reduced={} blend={} "
                 "src={} dst={} readsDstAlpha={} vp=({},{} {}x{}) -> nativeEfbEffect={}",
                 static_cast<const void*>(tex.ref.get()), i, tex.texObj.width(), tex.texObj.height(),
                 static_cast<uint32_t>(tex.texObj.format()), samplesReducedEfbCopy ? 1 : 0,
                 static_cast<uint32_t>(g_gxState.blendMode), static_cast<uint32_t>(g_gxState.blendFacSrc),
                 static_cast<uint32_t>(g_gxState.blendFacDst), readsDstAlpha ? 1 : 0, drawViewport.left,
                 drawViewport.top, drawViewport.width, drawViewport.height, nativeEfbEffect ? 1 : 0);
      }
    }
  }
  if (perspective && samplesRecentEfbCopy && gfx::frame_structure_dump_active()) {
    // TEMP (ViiSports Table Tennis grass flicker, user 2026-12-17): which fresh EFB copies the perspective
    // draws of a dumped frame sample (the eyes replay those draws with the flat frame's copies).
    // Only copies of 64x64 or larger (run base_1797548439: the 160 lines went to 32x32 copies at map 1/2).
    static uint32_t s_perspCopyLogs = 0;
    if (s_perspCopyLogs < 160u) {
      for (int i = 0; i < info.sampledTextures.size(); ++i) {
        if (!info.sampledTextures.test(i)) {
          continue;
        }
        const auto& tex = get_texture(static_cast<GXTexMapID>(i));
        if (!tex.ref || !tex.ref->is_recent_efb_copy(currentFrame) || tex.texObj.width() < 64u) {
          continue;
        }
        ++s_perspCopyLogs;
        Log.info("[frame-structure]   persp draw samples copy {} map={} {}x{} gxfmt={} copyFrame={} frame={} "
                 "vp=({},{} {}x{}) texgens={} absolute={} pnmtxidx={} cur={} eyePost=0x{:X} uncorrected=0x{:X} "
                 "dualTex={}",
                 static_cast<const void*>(tex.ref.get()), i, tex.texObj.width(), tex.texObj.height(),
                 static_cast<uint32_t>(tex.texObj.format()), tex.ref->lastEfbCopyFrame, currentFrame,
                 drawViewport.left, drawViewport.top, drawViewport.width, drawViewport.height,
                 static_cast<uint32_t>(g_gxState.numTexGens), layout.absolutePosRegion ? 1 : 0,
                 info.indexAttr.test(GX_VA_PNMTXIDX) ? 1 : 0, g_gxState.currentPnMtx, layout.eyePostMtxMask,
                 layout.eyeTexgenUncorrectedMask, (g_gxState.dualTex & 1u) != 0u ? 1 : 0);
        for (u32 t = 0; t < g_gxState.numTexGens && t < MaxTexCoord; ++t) {
          const auto& tcg = g_gxState.tcgs[t];
          Log.info("[frame-structure]     texgen {} type={} src={} mtx={} post={} norm={} idxAttr={}", t,
                   static_cast<uint32_t>(tcg.type), static_cast<uint32_t>(tcg.src), static_cast<uint32_t>(tcg.mtx),
                   static_cast<uint32_t>(tcg.postMtx), tcg.normalize ? 1 : 0,
                   info.indexAttr.test(GX_VA_TEX0MTXIDX + t) ? 1 : 0);
        }
      }
    }
    // TEMP (Golf shadows on Quest, user 2026-12-17: "some shadows move with player head"): for the first draw of a
    // dump frame that samples the 400x400 shadow copy, log post x PNMTX for each POS texgen with a post matrix. On a
    // static ground draw the product is model -> shadow texture; if it changes while only the head moves, the post
    // matrix was built for a different camera than PNMTX.
    static uint32_t s_golfProductLogs = 0;
    static uint64_t s_golfProductFrame = UINT64_MAX;
    if (s_golfProductLogs < 96u && s_golfProductFrame != currentFrame) {
      bool samples400 = false;
      for (int i = 0; i < info.sampledTextures.size(); ++i) {
        if (!info.sampledTextures.test(i)) {
          continue;
        }
        const auto& tex = get_texture(static_cast<GXTexMapID>(i));
        samples400 = samples400 || (tex.ref && tex.ref->is_recent_efb_copy(currentFrame) &&
                                    tex.texObj.width() == 400u && tex.texObj.height() == 400u);
      }
      if (samples400) {
        s_golfProductFrame = currentFrame;
        for (u32 t = 0; t < g_gxState.numTexGens && t < MaxTexCoord; ++t) {
          const auto& tcg = g_gxState.tcgs[t];
          const u32 slot = static_cast<u32>(tcg.mtx) / 3u;
          if (tcg.src != GX_TG_POS || tcg.type != GX_TG_MTX3x4 || tcg.postMtx == GX_PTIDENTITY || slot >= MaxPnMtx) {
            continue;
          }
          const u32 postIdx = (static_cast<u32>(tcg.postMtx) - GX_PTTEXMTX0) / 3u;
          if (postIdx >= MaxPTTexMtx) {
            continue;
          }
          ++s_golfProductLogs;
          const auto& a = g_gxState.ptTexMtxs[postIdx];
          const auto& b = g_gxState.pnMtx[slot].pos;
          float p[3][4];
          for (int r = 0; r < 3; ++r) {
            const auto& ar = *(&a.m0 + r);
            for (int c = 0; c < 4; ++c) {
              p[r][c] = ar[0] * b.m0[c] + ar[1] * b.m1[c] + ar[2] * b.m2[c] + (c == 3 ? ar[3] : 0.0f);
            }
          }
          Log.info("[golf-shadow-mtx] frame={} texgen={} pn={} post={} pnT=({:.1f},{:.1f},{:.1f}) "
                   "prod=[{:.5f} {:.5f} {:.5f} {:.4f} | {:.5f} {:.5f} {:.5f} {:.4f} | {:.5f} {:.5f} {:.5f} {:.4f}]",
                   currentFrame, t, slot, static_cast<u32>(tcg.postMtx), b.m0[3], b.m1[3], b.m2[3], p[0][0], p[0][1],
                   p[0][2], p[0][3], p[1][0], p[1][1], p[1][2], p[1][3], p[2][0], p[2][1], p[2][2], p[2][3]);
        }
      }
    }
  }
  // TEMP (Golf shadows on Quest): UniformReplayLayout::debugClass.
  uint8_t debugClass = 0;
  if (perspective) {
    for (int i = 0; i < info.sampledTextures.size(); ++i) {
      if (!info.sampledTextures.test(i)) {
        continue;
      }
      const auto& tex = get_texture(static_cast<GXTexMapID>(i));
      if (!tex.ref || !tex.ref->is_recent_efb_copy(currentFrame)) {
        continue;
      }
      if (static_cast<u32>(tex.texObj.format()) == 0x28u) {
        debugClass |= tex.texObj.width() == 400u && tex.texObj.height() == 400u ? 1u : 2u;
      } else {
        debugClass |= 4u;
      }
    }
    if (!samplesRecentEfbCopy && blends) {
      debugClass |= 8u;
    }
    if (!g_gxState.colorUpdate) {
      debugClass |= g_gxState.alphaUpdate ? 32u : 16u;
    }
  } else if (offscreenViewport) {
    // Offscreen bakes, left out of every replay (flat frame included): 64 the bake's own draws (shadow
    // casters), 128 its native effect passes (blur over the fresh copy).
    debugClass |= nativeEfbEffect ? 128u : 64u;
    // TEMP (Golf shadows on Quest, user 2026-12-18: "the shadows move with the club"): each bake draw of a
    // dumped frame, to find a caster drawn too large or off place in the 128x128 shadow map.
    static uint32_t s_bakeDrawLogs = 0;
    if (!nativeEfbEffect && s_bakeDrawLogs < 400u && gfx::frame_structure_dump_active()) {
      ++s_bakeDrawLogs;
      const auto& pj = g_gxState.proj;
      const u32 slot = std::min<u32>(g_gxState.currentPnMtx, MaxPnMtx - 1);
      const auto& pm = g_gxState.pnMtx[slot].pos;
      Log.info("[bake-draw] frame={} vp=({},{} {}x{}) proj=[{:.5f} {:.5f} {:.5f} {:.3f} | {:.5f} {:.5f} {:.5f} {:.3f}] "
               "pn={} idx={} m=[{:.3f} {:.3f} {:.3f} {:.2f} | {:.3f} {:.3f} {:.3f} {:.2f} | {:.3f} {:.3f} {:.3f} {:.2f}] "
               "blend={} src={} dst={} color={} alpha={} tev={} tex=0x{:X} chan={} vtxStart={}",
               currentFrame, drawViewport.left, drawViewport.top, drawViewport.width, drawViewport.height,
               pj.m0.m[0], pj.m0.m[1], pj.m0.m[2], pj.m0.m[3], pj.m1.m[0], pj.m1.m[1], pj.m1.m[2], pj.m1.m[3],
               g_gxState.currentPnMtx, info.indexAttr.test(GX_VA_PNMTXIDX) ? 1 : 0, pm.m0[0], pm.m0[1], pm.m0[2],
               pm.m0[3], pm.m1[0], pm.m1[1], pm.m1[2], pm.m1[3], pm.m2[0], pm.m2[1], pm.m2[2], pm.m2[3],
               static_cast<u32>(g_gxState.blendMode), static_cast<u32>(g_gxState.blendFacSrc),
               static_cast<u32>(g_gxState.blendFacDst), g_gxState.colorUpdate ? 1 : 0, g_gxState.alphaUpdate ? 1 : 0,
               static_cast<u32>(g_gxState.numTevStages), static_cast<u32>(info.sampledTextures.to_ulong()),
               static_cast<u32>(g_gxState.numChans), vtxStart);
    }
  }
  // Record every recent EFB copy sampled by this draw so unused mono passes can be pruned in VR (R3).
  if (samplesRecentEfbCopy) {
    for (int i = 0; i < info.sampledTextures.size(); ++i) {
      if (!info.sampledTextures.test(i)) {
        continue;
      }
      const auto& tex = get_texture(static_cast<GXTexMapID>(i));
      if (!tex.ref || !tex.ref->is_recent_efb_copy(currentFrame)) {
        continue;
      }
      const bool reduced = tex.ref->size.width < 200u || tex.ref->size.height < 200u;
      gfx::note_sampled_efb_copy(tex.ref.get(), nativeEfbEffect, perspective, reduced,
                                 drawViewport.left, drawViewport.top, drawViewport.width, drawViewport.height);
    }
  }
  const UniformReplayLayout replayLayout{
      .projectionOffset = static_cast<uint32_t>(projectionOffset),
      .positionOffset = static_cast<uint32_t>(positionOffset),
      .normalOffset = static_cast<uint32_t>(normalOffset),
      .positionMatrixMask = positionMatrixMask,
      .texgenMatrixMask = texgenMatrixMask,
      .lightsOffset = static_cast<uint32_t>(lightsOffset),
      .normalTexgenMatrixMask = layout.normalTexgenMask,
      .postMtxOffset = static_cast<uint32_t>(postMtxOffset),
      .eyePostMtxMask = postMtxOffset != 0 ? layout.eyePostMtxMask : 0u,
      .positionMatrixCount = layout.postexCount,
      .normalMatrixCount = layout.nrmCount,
      .perspective = perspective,
      .depthReset = !perspective && !g_gxState.colorUpdate && !g_gxState.alphaUpdate && g_gxState.depthCompare &&
                    g_gxState.depthFunc == GX_ALWAYS && g_gxState.depthUpdate,
      .indexedMatrices = info.indexAttr.test(GX_VA_PNMTXIDX),
      .vertexMotion = vertexMotion,
      .nativeEfbEffect = nativeEfbEffect,
      .compositeDepthCopy = nativeEfbEffect ? (alphaOverColorCopy ? compositeColorCopy : compositeDepthCopy) : nullptr,
      .compositeColorCopy = nativeEfbEffect && alphaOverColorCopy,
      .debugClass = debugClass,
  };

  if (!perspective || !frame_interpolation_active()) {
    g_gxState.stateDirty = false;
    return {
        .current = range,
        .interpolated = {},
        .replayLayout = replayLayout,
    };
  }

  gfx::Range previousUniform{};
  const auto interpolatedRanges = record_interpolation_draw(
      drawIdentity, effectiveProj, usedPnMtxMask,
      InterpolatedUniformLayout{
          .sourceUniformData = buf.data(),
          .uniformSize = range.size,
          .projectionOffset = projectionOffset,
          .positionOffset = positionOffset,
          .normalOffset = normalOffset,
          // A compacted position region holds the current matrix at slot 0.
          .currentMatrix = layout.absolutePosRegion ? std::min<size_t>(g_gxState.currentPnMtx, MaxPnMtx - 1) : 0,
          .indexedMatrices = info.indexAttr.test(GX_VA_PNMTXIDX),
          .vertexMotion = vertexMotion,
          .vertexShape = vertexShape,
      },
      &previousUniform);
  g_gxState.stateDirty = false;
  return {
      .current = range,
      .interpolated = interpolatedRanges,
      .previous = previousUniform,
      .replayLayout = replayLayout,
  };
}
} // namespace aurora::gx
