// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
// Register definitions: Copyright (c) 2020 MediaTek Inc. (GPL-2.0),
// as published in MiCode/mtkcam-kernel_device_modules, branch bsp-klimt-v-oss.
/*
 * KlimtCamCsiRegs_v0_2.h - MT6991 CSI_PHY_3_0 register map: the #defines of the headers in
 * camsys/isp8/cam/mtk_csi_phy_3_0/ collected in one file, names and values unchanged.
 */
#ifndef KLIMT_CAM_CSI_REGS_V0_2_H
#define KLIMT_CAM_CSI_REGS_V0_2_H

/* ---- mtk_cam-seninf-top.h ---- */
#define SENINF_TOP_ASYNC_SW_RST                          0x0000U
#define SENINF_TOP_ASYNC_SW_RST_SHIFT                    0U
#define SENINF_TOP_ASYNC_SW_RST_MASK                     (0x3fU << 0U)
#define SENINF_TOP_OUTMUX_SW_RST                         0x0004U
#define SENINF_TOP_OUTMUX_SW_RST_SHIFT                   0U
#define SENINF_TOP_OUTMUX_SW_RST_MASK                    (0x7fffffU << 0U)
#define SENINF_TOP_ASYNC_CG_EN                           0x0008U
#define SENINF_TOP_ASYNC_CG_EN_SHIFT                     0U
#define SENINF_TOP_ASYNC_CG_EN_MASK                      (0x3fU << 0U)
#define SENINF_TOP_OUTMUX_CG_EN                          0x000cU
#define SENINF_TOP_OUTMUX_CG_EN_SHIFT                    0U
#define SENINF_TOP_OUTMUX_CG_EN_MASK                     (0x7fffffU << 0U)
#define SENINF_TOP_CTRL                                  0x0018U
#define SENINF_TOP_INT_WCLR_EN_SHIFT                     0U
#define SENINF_TOP_INT_WCLR_EN_MASK                      (0x1U << 0U)
#define SENINF_TOP_VERIF_EN_SHIFT                        16U
#define SENINF_TOP_VERIF_EN_MASK                         (0x1U << 16U)
#define SENINF_TOP_SW_CFG_LEVEL_SHIFT                    24U
#define SENINF_TOP_SW_CFG_LEVEL_MASK                     (0x1U << 24U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS              0x0024U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_0_SHIFT      0U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_0_MASK       (0x1U << 0U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_1_SHIFT      1U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_1_MASK       (0x1U << 1U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_2_SHIFT      2U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_2_MASK       (0x1U << 2U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_3_SHIFT      3U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_3_MASK       (0x1U << 3U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_4_SHIFT      4U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_4_MASK       (0x1U << 4U)
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_5_SHIFT      5U
#define SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS_5_MASK       (0x1U << 5U)

/* ---- mtk_cam-seninf-async-top.h ---- */
#define SENINF_ASYTOP_SENINF_ASYNC_CFG                   0x0000U
#define SENINF_ASYTOP_TESTMDL_SEL_SHIFT                  0U
#define SENINF_ASYTOP_TESTMDL_SEL_MASK                   (0x3fU << 0U)
#define SENINF_ASYTOP_MIPI_SPLIT_SHIFT                   8U
#define SENINF_ASYTOP_MIPI_SPLIT_MASK                    (0xfffU << 8U)
#define SENINF_ASYTOP_DEBUG_EN_SHIFT                     24U
#define SENINF_ASYTOP_DEBUG_EN_MASK                      (0x3fU << 24U)

/* ---- mtk_cam-seninf-outmux.h ---- */
#define SENINF_OUTMUX_SW_CONFIG_MODE                     0x0000U
#define SENINF_OUTMUX_CONFIG_MODE_SHIFT                  0U
#define SENINF_OUTMUX_CONFIG_MODE_MASK                   (0x3U << 0U)
#define SENINF_OUTMUX_CFG_SIDEBAND_EN_SHIFT              8U
#define SENINF_OUTMUX_CFG_SIDEBAND_EN_MASK               (0x1U << 8U)
#define SENINF_OUTMUX_SLAVE_MODE_SHIFT                   16U
#define SENINF_OUTMUX_SLAVE_MODE_MASK                    (0x1U << 16U)
#define SENINF_OUTMUX_SLAVE_REF_SHIFT                    17U
#define SENINF_OUTMUX_SLAVE_REF_MASK                     (0x1fU << 17U)
#define SENINF_OUTMUX_PIX_MODE                           0x0008U
#define SENINF_OUTMUX_PIX_MODE_SHIFT                     0U
#define SENINF_OUTMUX_PIX_MODE_MASK                      (0x1U << 0U)
#define SENINF_OUTMUX_SOURCE_CONFIG_0                    0x000cU
#define SENINF_OUTMUX_VSYNC_SRC_SEL_SEN_SHIFT            0U
#define SENINF_OUTMUX_VSYNC_SRC_SEL_SEN_MASK             (0x3U << 0U)
#define SENINF_OUTMUX_VSYNC_SRC_SEL_MIPI_SHIFT           4U
#define SENINF_OUTMUX_VSYNC_SRC_SEL_MIPI_MASK            (0x7U << 4U)
#define SENINF_OUTMUX_REF_VC_SHIFT                       8U
#define SENINF_OUTMUX_REF_VC_MASK                        (0x1fU << 8U)
#define SENINF_OUTMUX_LAST_VC_SHIFT                      16U
#define SENINF_OUTMUX_LAST_VC_MASK                       (0x1fU << 16U)
#define SENINF_OUTMUX_SOURCE_CONFIG_1                    0x0010U
#define SENINF_OUTMUX_TAG_VC_0_SHIFT                     0U
#define SENINF_OUTMUX_TAG_VC_0_MASK                      (0x1fU << 0U)
#define SENINF_OUTMUX_TAG_VC_1_SHIFT                     8U
#define SENINF_OUTMUX_TAG_VC_1_MASK                      (0x1fU << 8U)
#define SENINF_OUTMUX_TAG_VC_2_SHIFT                     16U
#define SENINF_OUTMUX_TAG_VC_2_MASK                      (0x1fU << 16U)
#define SENINF_OUTMUX_TAG_VC_3_SHIFT                     24U
#define SENINF_OUTMUX_TAG_VC_3_MASK                      (0x1fU << 24U)
#define SENINF_OUTMUX_SOURCE_CONFIG_2                    0x0014U
#define SENINF_OUTMUX_TAG_VC_4_SHIFT                     0U
#define SENINF_OUTMUX_TAG_VC_4_MASK                      (0x1fU << 0U)
#define SENINF_OUTMUX_TAG_VC_5_SHIFT                     8U
#define SENINF_OUTMUX_TAG_VC_5_MASK                      (0x1fU << 8U)
#define SENINF_OUTMUX_TAG_VC_6_SHIFT                     16U
#define SENINF_OUTMUX_TAG_VC_6_MASK                      (0x1fU << 16U)
#define SENINF_OUTMUX_TAG_VC_7_SHIFT                     24U
#define SENINF_OUTMUX_TAG_VC_7_MASK                      (0x1fU << 24U)
#define SENINF_OUTMUX_SRC_SEL                            0x0018U
#define SENINF_OUTMUX_SRC_SEL_SEN_SHIFT                  0U
#define SENINF_OUTMUX_SRC_SEL_SEN_MASK                   (0x3U << 0U)
#define SENINF_OUTMUX_SRC_SEL_MIPI_SHIFT                 4U
#define SENINF_OUTMUX_SRC_SEL_MIPI_MASK                  (0x7U << 4U)
#define SENINF_OUTMUX_SW_CFG_DONE                        0x001cU
#define SENINF_OUTMUX_SW_CFG_DONE_SHIFT                  0U
#define SENINF_OUTMUX_SW_CFG_DONE_MASK                   (0x1U << 0U)
#define SENINF_OUTMUX_PATH_DBG_PORT_0                    0x0024U
#define SENINF_OUTMUX_PATH_DBG_PORT_0_SHIFT              0U
#define SENINF_OUTMUX_PATH_DBG_PORT_0_MASK               (0xffffffffU << 0U)
#define SENINF_OUTMUX_CAM_CFG_RDY                        0x002cU
#define SENINF_OUTMUX_CAM_CFG_RDY_SHIFT                  0U
#define SENINF_OUTMUX_CAM_CFG_RDY_MASK                   (0x1U << 0U)
#define SENINF_OUTMUX_SW_RST                             0x0034U
#define SENINF_OUTMUX_LOCAL_SW_RST_SHIFT                 0U
#define SENINF_OUTMUX_LOCAL_SW_RST_MASK                  (0x1U << 0U)
#define SENINF_OUTMUX_IRQ_EN                             0x0040U
#define SENINF_OUTMUX_CFG_DONE_IRQ_EN_SHIFT              0U
#define SENINF_OUTMUX_CFG_DONE_IRQ_EN_MASK               (0x1U << 0U)
#define SENINF_OUTMUX_REF_VSYNC_IRQ_EN_SHIFT             1U
#define SENINF_OUTMUX_REF_VSYNC_IRQ_EN_MASK              (0x1U << 1U)
#define SENINF_OUTMUX_CFG_OVERLAP_IRQ_EN_SHIFT           2U
#define SENINF_OUTMUX_CFG_OVERLAP_IRQ_EN_MASK            (0x1U << 2U)
#define SENINF_OUTMUX_CFG_LAG_HANG_IRQ_EN_SHIFT          3U
#define SENINF_OUTMUX_CFG_LAG_HANG_IRQ_EN_MASK           (0x1U << 3U)
#define SENINF_OUTMUX_PIXCVT_OVERRUN_IRQ_EN_SHIFT        4U
#define SENINF_OUTMUX_PIXCVT_OVERRUN_IRQ_EN_MASK         (0x1U << 4U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_0_SHIFT              8U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_0_MASK               (0x1U << 8U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_1_SHIFT              9U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_1_MASK               (0x1U << 9U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_2_SHIFT              10U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_2_MASK               (0x1U << 10U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_3_SHIFT              11U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_3_MASK               (0x1U << 11U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_4_SHIFT              12U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_4_MASK               (0x1U << 12U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_5_SHIFT              13U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_5_MASK               (0x1U << 13U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_6_SHIFT              14U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_6_MASK               (0x1U << 14U)
#define SENINF_OUTMUX_INCOMP_IRQ_EN_7_SHIFT              15U
#define SENINF_OUTMUX_INCOMP_IRQ_EN_7_MASK               (0x1U << 15U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_0_SHIFT            16U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_0_MASK             (0x1U << 16U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_1_SHIFT            17U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_1_MASK             (0x1U << 17U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_2_SHIFT            18U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_2_MASK             (0x1U << 18U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_3_SHIFT            19U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_3_MASK             (0x1U << 19U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_4_SHIFT            20U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_4_MASK             (0x1U << 20U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_5_SHIFT            21U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_5_MASK             (0x1U << 21U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_6_SHIFT            22U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_6_MASK             (0x1U << 22U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_7_SHIFT            23U
#define SENINF_OUTMUX_OVERSIZE_IRQ_EN_7_MASK             (0x1U << 23U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_0_SHIFT            24U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_0_MASK             (0x1U << 24U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_1_SHIFT            25U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_1_MASK             (0x1U << 25U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_2_SHIFT            26U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_2_MASK             (0x1U << 26U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_3_SHIFT            27U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_3_MASK             (0x1U << 27U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_4_SHIFT            28U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_4_MASK             (0x1U << 28U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_5_SHIFT            29U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_5_MASK             (0x1U << 29U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_6_SHIFT            30U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_6_MASK             (0x1U << 30U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_7_SHIFT            31U
#define SENINF_OUTMUX_TAG_DONE_IRQ_EN_7_MASK             (0x1U << 31U)
#define SENINF_OUTMUX_IRQ_STATUS                         0x0044U
#define SENINF_OUTMUX_CFG_DONE_IRQ_STATUS_SHIFT          0U
#define SENINF_OUTMUX_CFG_DONE_IRQ_STATUS_MASK           (0x1U << 0U)
#define SENINF_OUTMUX_REF_VSYNC_IRQ_STATUS_SHIFT         1U
#define SENINF_OUTMUX_REF_VSYNC_IRQ_STATUS_MASK          (0x1U << 1U)
#define SENINF_OUTMUX_CFG_OVERLAP_IRQ_STATUS_SHIFT       2U
#define SENINF_OUTMUX_CFG_OVERLAP_IRQ_STATUS_MASK        (0x1U << 2U)
#define SENINF_OUTMUX_CFG_LAG_HANG_IRQ_STATUS_SHIFT      3U
#define SENINF_OUTMUX_CFG_LAG_HANG_IRQ_STATUS_MASK       (0x1U << 3U)
#define SENINF_OUTMUX_PIXCVT_OVERRUN_IRQ_STATUS_SHIFT    4U
#define SENINF_OUTMUX_PIXCVT_OVERRUN_IRQ_STATUS_MASK     (0x1U << 4U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_0_SHIFT          8U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_0_MASK           (0x1U << 8U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_1_SHIFT          9U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_1_MASK           (0x1U << 9U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_2_SHIFT          10U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_2_MASK           (0x1U << 10U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_3_SHIFT          11U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_3_MASK           (0x1U << 11U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_4_SHIFT          12U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_4_MASK           (0x1U << 12U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_5_SHIFT          13U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_5_MASK           (0x1U << 13U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_6_SHIFT          14U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_6_MASK           (0x1U << 14U)
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_7_SHIFT          15U
#define SENINF_OUTMUX_INCOMP_IRQ_STATUS_7_MASK           (0x1U << 15U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_0_SHIFT        16U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_0_MASK         (0x1U << 16U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_1_SHIFT        17U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_1_MASK         (0x1U << 17U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_2_SHIFT        18U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_2_MASK         (0x1U << 18U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_3_SHIFT        19U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_3_MASK         (0x1U << 19U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_4_SHIFT        20U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_4_MASK         (0x1U << 20U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_5_SHIFT        21U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_5_MASK         (0x1U << 21U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_6_SHIFT        22U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_6_MASK         (0x1U << 22U)
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_7_SHIFT        23U
#define SENINF_OUTMUX_OVERSIZE_IRQ_STATUS_7_MASK         (0x1U << 23U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_0_SHIFT        24U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_0_MASK         (0x1U << 24U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_1_SHIFT        25U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_1_MASK         (0x1U << 25U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_2_SHIFT        26U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_2_MASK         (0x1U << 26U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_3_SHIFT        27U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_3_MASK         (0x1U << 27U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_4_SHIFT        28U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_4_MASK         (0x1U << 28U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_5_SHIFT        29U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_5_MASK         (0x1U << 29U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_6_SHIFT        30U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_6_MASK         (0x1U << 30U)
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_7_SHIFT        31U
#define SENINF_OUTMUX_TAG_DONE_IRQ_STATUS_7_MASK         (0x1U << 31U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_0                    0x0080U
#define SENINF_OUTMUX_FILT_EN_0_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_0_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_0_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_0_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_0_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_0_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_0_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_0_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_SIZE_0                         0x0084U
#define SENINF_OUTMUX_HSIZE_0_SHIFT                      0U
#define SENINF_OUTMUX_HSIZE_0_MASK                       (0xffffU << 0U)
#define SENINF_OUTMUX_VSIZE_0_SHIFT                      16U
#define SENINF_OUTMUX_VSIZE_0_MASK                       (0xffffU << 16U)
#define SENINF_OUTMUX_TAG_DBG_PORT_0                     0x0090U
#define SENINF_OUTMUX_TAG_DBG_PORT_0_SHIFT               0U
#define SENINF_OUTMUX_TAG_DBG_PORT_0_MASK                (0xffffffffU << 0U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_1                    0x009cU
#define SENINF_OUTMUX_FILT_EN_1_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_1_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_1_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_1_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_1_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_1_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_1_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_1_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_2                    0x00b8U
#define SENINF_OUTMUX_FILT_EN_2_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_2_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_2_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_2_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_2_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_2_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_2_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_2_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_3                    0x00d4U
#define SENINF_OUTMUX_FILT_EN_3_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_3_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_3_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_3_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_3_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_3_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_3_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_3_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_4                    0x00f0U
#define SENINF_OUTMUX_FILT_EN_4_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_4_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_4_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_4_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_4_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_4_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_4_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_4_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_5                    0x010cU
#define SENINF_OUTMUX_FILT_EN_5_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_5_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_5_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_5_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_5_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_5_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_5_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_5_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_6                    0x0128U
#define SENINF_OUTMUX_FILT_EN_6_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_6_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_6_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_6_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_6_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_6_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_6_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_6_MASK                     (0x3fU << 16U)
#define SENINF_OUTMUX_TAG_VCDT_FILT_7                    0x0144U
#define SENINF_OUTMUX_FILT_EN_7_SHIFT                    0U
#define SENINF_OUTMUX_FILT_EN_7_MASK                     (0x1U << 0U)
#define SENINF_OUTMUX_FILT_DT_IGNORE_7_SHIFT             4U
#define SENINF_OUTMUX_FILT_DT_IGNORE_7_MASK              (0x1U << 4U)
#define SENINF_OUTMUX_FILT_VC_7_SHIFT                    8U
#define SENINF_OUTMUX_FILT_VC_7_MASK                     (0x1fU << 8U)
#define SENINF_OUTMUX_FILT_DT_7_SHIFT                    16U
#define SENINF_OUTMUX_FILT_DT_7_MASK                     (0x3fU << 16U)

/* ---- mtk_cam-seninf-mipi_csi_top_ctrl.h ---- */
#define CSI_CSR_TOP_CK_EN                                0x0004U
#define CSR_TOP_CK_EN_SHIFT                              0U
#define CSR_TOP_CK_EN_MASK                               (0xffffffffU << 0U)
#define CSI_CSR_TOP_SW_RESET_B                           0x0008U
#define CSR_TOP_SW_RESET_SHIFT                           0U
#define CSR_TOP_SW_RESET_MASK                            (0xffffffffU << 0U)
#define CSI_CSR_TOP_MUX_SEL                              0x000cU
#define CSR_CSI_TOP_MUX_SEL_SHIFT                        0U
#define CSR_CSI_TOP_MUX_SEL_MASK                         (0xffffffffU << 0U)

/* ---- mtk_cam-seninf-mipi-rx-ana-cdphy-csi0a.h ---- */
#define CDPHY_RX_ANA_0                                   0x0000U
#define RG_CSI0_BG_CORE_EN_SHIFT                         0U
#define RG_CSI0_BG_CORE_EN_MASK                          (0x1U << 0U)
#define RG_CSI0_BG_LPF_EN_SHIFT                          1U
#define RG_CSI0_BG_LPF_EN_MASK                           (0x1U << 1U)
#define RG_CSI0_CPHY_T0_EN_SHIFT                         2U
#define RG_CSI0_CPHY_T0_EN_MASK                          (0x1U << 2U)
#define RG_CSI0_CPHY_T1_EN_SHIFT                         3U
#define RG_CSI0_CPHY_T1_EN_MASK                          (0x1U << 3U)
#define RG_CSI0_EQ_PROTECT_EN_SHIFT                      4U
#define RG_CSI0_EQ_PROTECT_EN_MASK                       (0x1U << 4U)
#define RG_CSI0_BYTE_CK_RSTB_SEL_SHIFT                   5U
#define RG_CSI0_BYTE_CK_RSTB_SEL_MASK                    (0x1U << 5U)
#define RG_CSI0_CPHY_T0_HSMODE_EN_SHIFT                  6U
#define RG_CSI0_CPHY_T0_HSMODE_EN_MASK                   (0x1U << 6U)
#define RG_CSI0_CPHY_T1_HSMODE_EN_SHIFT                  7U
#define RG_CSI0_CPHY_T1_HSMODE_EN_MASK                   (0x1U << 7U)
#define RG_CSI0_DPHY_L0_CKSEL_SHIFT                      8U
#define RG_CSI0_DPHY_L0_CKSEL_MASK                       (0x1U << 8U)
#define RG_CSI0_DPHY_L1_CKSEL_SHIFT                      9U
#define RG_CSI0_DPHY_L1_CKSEL_MASK                       (0x1U << 9U)
#define RG_CSI0_DPHY_L2_CKSEL_SHIFT                      10U
#define RG_CSI0_DPHY_L2_CKSEL_MASK                       (0x1U << 10U)
#define RG_CSI0_CDPHY_OS_CAL_RSTB_SHIFT                  11U
#define RG_CSI0_CDPHY_OS_CAL_RSTB_MASK                   (0x1U << 11U)
#define RG_CSI0_DPHY_L0_CKMODE_EN_SHIFT                  12U
#define RG_CSI0_DPHY_L0_CKMODE_EN_MASK                   (0x1U << 12U)
#define RG_CSI0_DPHY_L1_CKMODE_EN_SHIFT                  13U
#define RG_CSI0_DPHY_L1_CKMODE_EN_MASK                   (0x1U << 13U)
#define RG_CSI0_DPHY_L2_CKMODE_EN_SHIFT                  14U
#define RG_CSI0_DPHY_L2_CKMODE_EN_MASK                   (0x1U << 14U)
#define RG_CSI0_CDPHY_32XCK_CG_ENB_SHIFT                 15U
#define RG_CSI0_CDPHY_32XCK_CG_ENB_MASK                  (0x1U << 15U)
#define RG_CSI0_CDPHY_L0_T0_BYTECK_INVERT_SHIFT          16U
#define RG_CSI0_CDPHY_L0_T0_BYTECK_INVERT_MASK           (0x1U << 16U)
#define RG_CSI0_DPHY_L1_BYTECK_INVERT_SHIFT              17U
#define RG_CSI0_DPHY_L1_BYTECK_INVERT_MASK               (0x1U << 17U)
#define RG_CSI0_CDPHY_L2_T1_BYTECK_INVERT_SHIFT          18U
#define RG_CSI0_CDPHY_L2_T1_BYTECK_INVERT_MASK           (0x1U << 18U)
#define RG_CSI0_CDPHY_BYTE_CK_SEL_SHIFT                  19U
#define RG_CSI0_CDPHY_BYTE_CK_SEL_MASK                   (0x1U << 19U)
#define RG_CSI0_CPHY_EN_SHIFT                            20U
#define RG_CSI0_CPHY_EN_MASK                             (0x1U << 20U)
#define RG_CSI0_CPHY_T0_CDR_FIRST_EDGE_EN_SHIFT          21U
#define RG_CSI0_CPHY_T0_CDR_FIRST_EDGE_EN_MASK           (0x1U << 21U)
#define RG_CSI0_CPHY_T1_CDR_FIRST_EDGE_EN_SHIFT          22U
#define RG_CSI0_CPHY_T1_CDR_FIRST_EDGE_EN_MASK           (0x1U << 22U)
#define RG_CSI0_CDPHY_L0_T0_FORCE_INIT_SHIFT             24U
#define RG_CSI0_CDPHY_L0_T0_FORCE_INIT_MASK              (0x1U << 24U)
#define RG_CSI0_DPHY_L1_FORCE_INIT_SHIFT                 25U
#define RG_CSI0_DPHY_L1_FORCE_INIT_MASK                  (0x1U << 25U)
#define RG_CSI0_CDPHY_L2_T1_FORCE_INIT_SHIFT             26U
#define RG_CSI0_CDPHY_L2_T1_FORCE_INIT_MASK              (0x1U << 26U)
#define RG_CSI0_CDPHY_L0_T0_SYNC_INIT_CTRL_SHIFT         28U
#define RG_CSI0_CDPHY_L0_T0_SYNC_INIT_CTRL_MASK          (0x1U << 28U)
#define RG_CSI0_DPHY_L1_SYNC_INIT_CTRL_SHIFT             29U
#define RG_CSI0_DPHY_L1_SYNC_INIT_CTRL_MASK              (0x1U << 29U)
#define RG_CSI0_CDPHY_L2_T1_SYNC_INIT_CTRL_SHIFT         30U
#define RG_CSI0_CDPHY_L2_T1_SYNC_INIT_CTRL_MASK          (0x1U << 30U)
#define RG_CSI0_FORCE_HSRT_EN_SHIFT                      31U
#define RG_CSI0_FORCE_HSRT_EN_MASK                       (0x1U << 31U)
#define CDPHY_RX_ANA_1                                   0x0004U
#define RG_CSI0_BG_LPRX_VTL_SEL_SHIFT                    0U
#define RG_CSI0_BG_LPRX_VTL_SEL_MASK                     (0x7U << 0U)
#define RG_CSI0_BG_LPRX_VTH_SEL_SHIFT                    4U
#define RG_CSI0_BG_LPRX_VTH_SEL_MASK                     (0x7U << 4U)
#define RG_CSI0_BG_VREF_SEL_SHIFT                        8U
#define RG_CSI0_BG_VREF_SEL_MASK                         (0xfU << 8U)
#define RG_CSI0_CDPHY_DELAYCAL_CK_SEL_SHIFT              12U
#define RG_CSI0_CDPHY_DELAYCAL_CK_SEL_MASK               (0x7U << 12U)
#define RG_CSI0_CDPHY_EQ_DES_VREF_SEL_SHIFT              16U
#define RG_CSI0_CDPHY_EQ_DES_VREF_SEL_MASK               (0x7U << 16U)
#define RG_CSI0_CDPHY_DELAY_VREF_SEL_SHIFT               20U
#define RG_CSI0_CDPHY_DELAY_VREF_SEL_MASK                (0x7U << 20U)
#define RG_CSI0_DPHY_L0_DELAYCAL_EN_SHIFT                24U
#define RG_CSI0_DPHY_L0_DELAYCAL_EN_MASK                 (0x1U << 24U)
#define RG_CSI0_DPHY_L1_DELAYCAL_EN_SHIFT                25U
#define RG_CSI0_DPHY_L1_DELAYCAL_EN_MASK                 (0x1U << 25U)
#define RG_CSI0_DPHY_L2_DELAYCAL_EN_SHIFT                26U
#define RG_CSI0_DPHY_L2_DELAYCAL_EN_MASK                 (0x1U << 26U)
#define RG_CSI0_DPHY_L0_DELAYCAL_RSTB_SHIFT              28U
#define RG_CSI0_DPHY_L0_DELAYCAL_RSTB_MASK               (0x1U << 28U)
#define RG_CSI0_DPHY_L1_DELAYCAL_RSTB_SHIFT              29U
#define RG_CSI0_DPHY_L1_DELAYCAL_RSTB_MASK               (0x1U << 29U)
#define RG_CSI0_DPHY_L2_DELAYCAL_RSTB_SHIFT              30U
#define RG_CSI0_DPHY_L2_DELAYCAL_RSTB_MASK               (0x1U << 30U)
#define CDPHY_RX_ANA_2                                   0x0008U
#define RG_CSI0_L0P_T0A_HSRT_CODE_SHIFT                  0U
#define RG_CSI0_L0P_T0A_HSRT_CODE_MASK                   (0x1fU << 0U)
#define RG_CSI0_L0N_T0B_HSRT_CODE_SHIFT                  8U
#define RG_CSI0_L0N_T0B_HSRT_CODE_MASK                   (0x1fU << 8U)
#define RG_CSI0_CPHY_T0_CDR_SELF_CAL_EN_SHIFT            16U
#define RG_CSI0_CPHY_T0_CDR_SELF_CAL_EN_MASK             (0x1U << 16U)
#define RG_CSI0_CPHY_T1_CDR_SELF_CAL_EN_SHIFT            17U
#define RG_CSI0_CPHY_T1_CDR_SELF_CAL_EN_MASK             (0x1U << 17U)
#define RG_CSI0_CPHY_T0_DELAYCAL_EN_SHIFT                20U
#define RG_CSI0_CPHY_T0_DELAYCAL_EN_MASK                 (0x1U << 20U)
#define RG_CSI0_CPHY_T1_DELAYCAL_EN_SHIFT                21U
#define RG_CSI0_CPHY_T1_DELAYCAL_EN_MASK                 (0x1U << 21U)
#define RG_CSI0_CPHY_T0_DELAYCAL_RSTB_SHIFT              22U
#define RG_CSI0_CPHY_T0_DELAYCAL_RSTB_MASK               (0x1U << 22U)
#define RG_CSI0_CPHY_T1_DELAYCAL_RSTB_SHIFT              23U
#define RG_CSI0_CPHY_T1_DELAYCAL_RSTB_MASK               (0x1U << 23U)
#define RG_CSI0_BG_ALP_RX_VTL_SEL_SHIFT                  24U
#define RG_CSI0_BG_ALP_RX_VTL_SEL_MASK                   (0x7U << 24U)
#define RG_CSI0_BG_ALP_RX_VTH_SEL_SHIFT                  28U
#define RG_CSI0_BG_ALP_RX_VTH_SEL_MASK                   (0x7U << 28U)
#define CDPHY_RX_ANA_3                                   0x000cU
#define RG_CSI0_L1P_T0C_HSRT_CODE_SHIFT                  0U
#define RG_CSI0_L1P_T0C_HSRT_CODE_MASK                   (0x1fU << 0U)
#define RG_CSI0_L1N_T1A_HSRT_CODE_SHIFT                  8U
#define RG_CSI0_L1N_T1A_HSRT_CODE_MASK                   (0x1fU << 8U)
#define RG_CSI0_OS_CAL_CNT_SEL_SHIFT                     16U
#define RG_CSI0_OS_CAL_CNT_SEL_MASK                      (0x3U << 16U)
#define RG_CSI0_EQ_DES_VREF_SEL_SHIFT                    20U
#define RG_CSI0_EQ_DES_VREF_SEL_MASK                     (0x3fU << 20U)
#define RG_CSI0_CDPHY_16BIT_SEL_SHIFT                    27U
#define RG_CSI0_CDPHY_16BIT_SEL_MASK                     (0x1U << 27U)
#define RG_CSI0_DPHY_L0_PN_SWAP_EN_SHIFT                 28U
#define RG_CSI0_DPHY_L0_PN_SWAP_EN_MASK                  (0x1U << 28U)
#define RG_CSI0_DPHY_L1_PN_SWAP_EN_SHIFT                 29U
#define RG_CSI0_DPHY_L1_PN_SWAP_EN_MASK                  (0x1U << 29U)
#define RG_CSI0_DPHY_L2_PN_SWAP_EN_SHIFT                 30U
#define RG_CSI0_DPHY_L2_PN_SWAP_EN_MASK                  (0x1U << 30U)
#define CDPHY_RX_ANA_4                                   0x0010U
#define RG_CSI0_L2P_T1B_HSRT_CODE_SHIFT                  0U
#define RG_CSI0_L2P_T1B_HSRT_CODE_MASK                   (0x1fU << 0U)
#define RG_CSI0_L2N_T1C_HSRT_CODE_SHIFT                  8U
#define RG_CSI0_L2N_T1C_HSRT_CODE_MASK                   (0x1fU << 8U)
#define RG_CSI0_CPHY_T0_CDR_RSTB_CODE_SHIFT              16U
#define RG_CSI0_CPHY_T0_CDR_RSTB_CODE_MASK               (0x7U << 16U)
#define RG_CSI0_CPHY_T0_CDR_SEC_EDGE_CODE_SHIFT          20U
#define RG_CSI0_CPHY_T0_CDR_SEC_EDGE_CODE_MASK           (0x7U << 20U)
#define RG_CSI0_CPHY_T1_CDR_RSTB_CODE_SHIFT              24U
#define RG_CSI0_CPHY_T1_CDR_RSTB_CODE_MASK               (0x7U << 24U)
#define RG_CSI0_CPHY_T1_CDR_SEC_EDGE_CODE_SHIFT          28U
#define RG_CSI0_CPHY_T1_CDR_SEC_EDGE_CODE_MASK           (0x7U << 28U)
#define CDPHY_RX_ANA_5                                   0x0014U
#define RG_CSI0_CDPHY_EQ_BW_SHIFT                        0U
#define RG_CSI0_CDPHY_EQ_BW_MASK                         (0x3U << 0U)
#define RG_CSI0_CDPHY_EQ_IS_SHIFT                        2U
#define RG_CSI0_CDPHY_EQ_IS_MASK                         (0x3U << 2U)
#define RG_CSI0_CDPHY_EQ_DG0_EN_SHIFT                    4U
#define RG_CSI0_CDPHY_EQ_DG0_EN_MASK                     (0x1U << 4U)
#define RG_CSI0_CDPHY_EQ_DG1_EN_SHIFT                    5U
#define RG_CSI0_CDPHY_EQ_DG1_EN_MASK                     (0x1U << 5U)
#define RG_CSI0_CDPHY_EQ_LATCH_EN_SHIFT                  6U
#define RG_CSI0_CDPHY_EQ_LATCH_EN_MASK                   (0x1U << 6U)
#define RG_CSI0_CDPHY_EQ_IS_RDC_SHIFT                    7U
#define RG_CSI0_CDPHY_EQ_IS_RDC_MASK                     (0x1U << 7U)
#define RG_CSI0_CDPHY_EQ_SR0_SHIFT                       8U
#define RG_CSI0_CDPHY_EQ_SR0_MASK                        (0xfU << 8U)
#define RG_CSI0_CDPHY_EQ_SR1_SHIFT                       12U
#define RG_CSI0_CDPHY_EQ_SR1_MASK                        (0xfU << 12U)
#define RG_CSI0_L0_T0AB_EQ_MON_EN_SHIFT                  16U
#define RG_CSI0_L0_T0AB_EQ_MON_EN_MASK                   (0x1U << 16U)
#define RG_CSI0_L1_T1AB_EQ_MON_EN_SHIFT                  17U
#define RG_CSI0_L1_T1AB_EQ_MON_EN_MASK                   (0x1U << 17U)
#define RG_CSI0_L2_T1BC_EQ_MON_EN_SHIFT                  18U
#define RG_CSI0_L2_T1BC_EQ_MON_EN_MASK                   (0x1U << 18U)
#define RG_CSI0_XX_T0BC_EQ_MON_EN_SHIFT                  24U
#define RG_CSI0_XX_T0BC_EQ_MON_EN_MASK                   (0x1U << 24U)
#define RG_CSI0_XX_T0CA_EQ_MON_EN_SHIFT                  25U
#define RG_CSI0_XX_T0CA_EQ_MON_EN_MASK                   (0x1U << 25U)
#define RG_CSI0_XX_T1CA_EQ_MON_EN_SHIFT                  26U
#define RG_CSI0_XX_T1CA_EQ_MON_EN_MASK                   (0x1U << 26U)
#define RG_CSI0_ULPS_IGNORE_EN_SHIFT                     30U
#define RG_CSI0_ULPS_IGNORE_EN_MASK                      (0x1U << 30U)
#define RG_CSI0_DA_ULPS_EN_INV_SHIFT                     31U
#define RG_CSI0_DA_ULPS_EN_INV_MASK                      (0x1U << 31U)
#define CDPHY_RX_ANA_6                                   0x0018U
#define RG_CSI0_CPHY_T0_CDR_AB_WIDTH_SHIFT               0U
#define RG_CSI0_CPHY_T0_CDR_AB_WIDTH_MASK                (0x3fU << 0U)
#define RG_CSI0_CPHY_T0_CDR_BC_WIDTH_SHIFT               8U
#define RG_CSI0_CPHY_T0_CDR_BC_WIDTH_MASK                (0x3fU << 8U)
#define RG_CSI0_CPHY_T0_CDR_CA_WIDTH_SHIFT               16U
#define RG_CSI0_CPHY_T0_CDR_CA_WIDTH_MASK                (0x3fU << 16U)
#define RG_CSI0_CPHY_T0_CDR_CK_DELAY_SHIFT               24U
#define RG_CSI0_CPHY_T0_CDR_CK_DELAY_MASK                (0x3fU << 24U)
#define CDPHY_RX_ANA_7                                   0x001cU
#define RG_CSI0_CPHY_T1_CDR_AB_WIDTH_SHIFT               0U
#define RG_CSI0_CPHY_T1_CDR_AB_WIDTH_MASK                (0x3fU << 0U)
#define RG_CSI0_CPHY_T1_CDR_BC_WIDTH_SHIFT               8U
#define RG_CSI0_CPHY_T1_CDR_BC_WIDTH_MASK                (0x3fU << 8U)
#define RG_CSI0_CPHY_T1_CDR_CA_WIDTH_SHIFT               16U
#define RG_CSI0_CPHY_T1_CDR_CA_WIDTH_MASK                (0x3fU << 16U)
#define RG_CSI0_CPHY_T1_CDR_CK_DELAY_SHIFT               24U
#define RG_CSI0_CPHY_T1_CDR_CK_DELAY_MASK                (0x3fU << 24U)
#define CDPHY_RX_ANA_8                                   0x0020U
#define RG_CSI0_RESERVE_SHIFT                            0U
#define RG_CSI0_RESERVE_MASK                             (0xffffU << 0U)
#define RG_CSI0_L0_T0AB_EQ_OS_CAL_EN_SHIFT               16U
#define RG_CSI0_L0_T0AB_EQ_OS_CAL_EN_MASK                (0x1U << 16U)
#define RG_CSI0_L1_T1AB_EQ_OS_CAL_EN_SHIFT               17U
#define RG_CSI0_L1_T1AB_EQ_OS_CAL_EN_MASK                (0x1U << 17U)
#define RG_CSI0_L2_T1BC_EQ_OS_CAL_EN_SHIFT               18U
#define RG_CSI0_L2_T1BC_EQ_OS_CAL_EN_MASK                (0x1U << 18U)
#define RG_CSI0_XX_T0BC_EQ_OS_CAL_EN_SHIFT               19U
#define RG_CSI0_XX_T0BC_EQ_OS_CAL_EN_MASK                (0x1U << 19U)
#define RG_CSI0_XX_T0CA_EQ_OS_CAL_EN_SHIFT               20U
#define RG_CSI0_XX_T0CA_EQ_OS_CAL_EN_MASK                (0x1U << 20U)
#define RG_CSI0_XX_T1CA_EQ_OS_CAL_EN_SHIFT               21U
#define RG_CSI0_XX_T1CA_EQ_OS_CAL_EN_MASK                (0x1U << 21U)
#define RG_CSI0_OS_CAL_SEL_SHIFT                         24U
#define RG_CSI0_OS_CAL_SEL_MASK                          (0x7U << 24U)
#define RG_CSI0_OS_CAL_DIV_SHIFT                         28U
#define RG_CSI0_OS_CAL_DIV_MASK                          (0x7U << 28U)
#define RG_CSI0_CDPHY_OS_CAL_SCAN_MODE_SHIFT             31U
#define RG_CSI0_CDPHY_OS_CAL_SCAN_MODE_MASK              (0x1U << 31U)
#define CDPHY_RX_ANA_13                                  0x0034U
#define RG_CSI0_CPHY_T0_CDR_SEL_CODE_SHIFT               0U
#define RG_CSI0_CPHY_T0_CDR_SEL_CODE_MASK                (0x1fU << 0U)
#define RG_CSI0_CPHY_T1_CDR_SEL_CODE_SHIFT               8U
#define RG_CSI0_CPHY_T1_CDR_SEL_CODE_MASK                (0x1fU << 8U)
#define RG_CSI0_CDPHY_EQ_BW_RDC_SHIFT                    16U
#define RG_CSI0_CDPHY_EQ_BW_RDC_MASK                     (0x3U << 16U)
#define CDPHY_RX_ANA_14                                  0x0038U
#define RG_CSI0_BG_LDO_VSHIFTL_SEL_SHIFT                 0U
#define RG_CSI0_BG_LDO_VSHIFTL_SEL_MASK                  (0x7U << 0U)
#define RG_CSI0_BG_LDO_VSHIFTH_SEL_SHIFT                 4U
#define RG_CSI0_BG_LDO_VSHIFTH_SEL_MASK                  (0x7U << 4U)
#define RG_CSI0_CDPHY_EQ_OS_IS_SHIFT                     8U
#define RG_CSI0_CDPHY_EQ_OS_IS_MASK                      (0x1U << 8U)
#define RG_CSI0_XX_T1CA_EQ_OS_CAL_CPLT_CG_EN_SHIFT       16U
#define RG_CSI0_XX_T1CA_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 16U)
#define RG_CSI0_XX_T0CA_EQ_OS_CAL_CPLT_CG_EN_SHIFT       17U
#define RG_CSI0_XX_T0CA_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 17U)
#define RG_CSI0_XX_T0BC_EQ_OS_CAL_CPLT_CG_EN_SHIFT       18U
#define RG_CSI0_XX_T0BC_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 18U)
#define RG_CSI0_L2_T1BC_EQ_OS_CAL_CPLT_CG_EN_SHIFT       19U
#define RG_CSI0_L2_T1BC_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 19U)
#define RG_CSI0_L1_T1AB_EQ_OS_CAL_CPLT_CG_EN_SHIFT       20U
#define RG_CSI0_L1_T1AB_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 20U)
#define RG_CSI0_L0_T0AB_EQ_OS_CAL_CPLT_CG_EN_SHIFT       21U
#define RG_CSI0_L0_T0AB_EQ_OS_CAL_CPLT_CG_EN_MASK        (0x1U << 21U)
#define RG_CSI0_LDO_LP_EN_SHIFT                          24U
#define RG_CSI0_LDO_LP_EN_MASK                           (0x1U << 24U)
#define RG_CSI0_LDO_X26M_EN_SHIFT                        25U
#define RG_CSI0_LDO_X26M_EN_MASK                         (0x1U << 25U)
#define RG_CSI0_LDO_RIPPLE_BLOCKER_EN_SHIFT              26U
#define RG_CSI0_LDO_RIPPLE_BLOCKER_EN_MASK               (0x1U << 26U)
#define CDPHY_RX_ANA_AD_0                                0x0048U
#define RO_AD_CSI0_CDPHY_L0P_T0A_LPRX_OUT_SHIFT          0U
#define RO_AD_CSI0_CDPHY_L0P_T0A_LPRX_OUT_MASK           (0x1U << 0U)
#define RO_AD_CSI0_CDPHY_L0N_T0B_LPRX_OUT_SHIFT          1U
#define RO_AD_CSI0_CDPHY_L0N_T0B_LPRX_OUT_MASK           (0x1U << 1U)
#define RO_AD_CSI0_CDPHY_L1P_T0C_LPRX_OUT_SHIFT          4U
#define RO_AD_CSI0_CDPHY_L1P_T0C_LPRX_OUT_MASK           (0x1U << 4U)
#define RO_AD_CSI0_CDPHY_L1N_T1A_LPRX_OUT_SHIFT          5U
#define RO_AD_CSI0_CDPHY_L1N_T1A_LPRX_OUT_MASK           (0x1U << 5U)
#define RO_AD_CSI0_CDPHY_L2P_T1B_LPRX_OUT_SHIFT          8U
#define RO_AD_CSI0_CDPHY_L2P_T1B_LPRX_OUT_MASK           (0x1U << 8U)
#define RO_AD_CSI0_CDPHY_L2N_T1C_LPRX_OUT_SHIFT          9U
#define RO_AD_CSI0_CDPHY_L2N_T1C_LPRX_OUT_MASK           (0x1U << 9U)
#define CDPHY_RX_ANA_AD_1                                0x0058U
#define RO_AD_CSI0_CPHY_T0_ALPRX_OUT_SHIFT               0U
#define RO_AD_CSI0_CPHY_T0_ALPRX_OUT_MASK                (0x1U << 0U)
#define RO_AD_CSI0_CPHY_T1_ALPRX_OUT_SHIFT               4U
#define RO_AD_CSI0_CPHY_T1_ALPRX_OUT_MASK                (0x1U << 4U)
#define CDPHY_RX_ANA_AD_HS_0                             0x00a0U
#define RO_AD_CSI0_CPHY_T0BC_SHIFT                       0U
#define RO_AD_CSI0_CPHY_T0BC_MASK                        (0xffffU << 0U)
#define RO_AD_CSI0_CDPHY_L0_T0AB_SHIFT                   16U
#define RO_AD_CSI0_CDPHY_L0_T0AB_MASK                    (0xffffU << 16U)
#define CDPHY_RX_ANA_SETTING_0                           0x00f0U
#define CSR_CSI_CLK_MON_SHIFT                            0U
#define CSR_CSI_CLK_MON_MASK                             (0x1U << 0U)
#define CSR_CSI_CLK_EN_SHIFT                             1U
#define CSR_CSI_CLK_EN_MASK                              (0x1U << 1U)
#define CSR_ANA_REF_CK_SEL_SHIFT                         3U
#define CSR_ANA_REF_CK_SEL_MASK                          (0x1U << 3U)
#define CSR_ASYNC_FIFO_GATING_SEL_SHIFT                  4U
#define CSR_ASYNC_FIFO_GATING_SEL_MASK                   (0xfU << 4U)
#define CSR_CSI_MON_MUX_SHIFT                            8U
#define CSR_CSI_MON_MUX_MASK                             (0xffU << 8U)
#define CSR_CSI_RST_MODE_SHIFT                           16U
#define CSR_CSI_RST_MODE_MASK                            (0x3U << 16U)
#define DATA_VALID_GAP_SHIFT                             18U
#define DATA_VALID_GAP_MASK                              (0x3U << 18U)
#define DATA_VALID_MODE_SHIFT                            20U
#define DATA_VALID_MODE_MASK                             (0x3U << 20U)
#define CSR_SW_RST_SHIFT                                 24U
#define CSR_SW_RST_MASK                                  (0xfU << 24U)
#define DPHY_SYNC_INIT_EXTEND_EN_SHIFT                   28U
#define DPHY_SYNC_INIT_EXTEND_EN_MASK                    (0x1U << 28U)
#define DPHY_DELAY_APPLY_D1T_EN_SHIFT                    29U
#define DPHY_DELAY_APPLY_D1T_EN_MASK                     (0x1U << 29U)
#define DPHY_LRTE_DUMMY_VALID_SHIFT                      30U
#define DPHY_LRTE_DUMMY_VALID_MASK                       (0x1U << 30U)
#define DPHY_SYNC_INIT_LRTE_SHIFT                        31U
#define DPHY_SYNC_INIT_LRTE_MASK                         (0x1U << 31U)
#define CDPHY_RX_ANA_SETTING_1                           0x00f4U
#define RG_CSI0_CDPHY_FMCK_SEL_SHIFT                     0U
#define RG_CSI0_CDPHY_FMCK_SEL_MASK                      (0x3U << 0U)
#define RG_AFIFO_DUMMY_VALID_EN_SHIFT                    2U
#define RG_AFIFO_DUMMY_VALID_EN_MASK                     (0x1U << 2U)
#define RG_SPLIT_EN_SHIFT                                3U
#define RG_SPLIT_EN_MASK                                 (0x1U << 3U)
#define RG_CSI0_ASYNC_OPTION_SHIFT                       4U
#define RG_CSI0_ASYNC_OPTION_MASK                        (0xfU << 4U)
#define RG_CAL_METHOD_3S_SHIFT                           8U
#define RG_CAL_METHOD_3S_MASK                            (0x1U << 8U)
#define RG_DA_SYNC_INIT_D1T_SEL_SHIFT                    9U
#define RG_DA_SYNC_INIT_D1T_SEL_MASK                     (0x1U << 9U)
#define CSR_CSI0_DPHY_L0_ASYNC_FIFO_CG_DIS_SHIFT         12U
#define CSR_CSI0_DPHY_L0_ASYNC_FIFO_CG_DIS_MASK          (0x1U << 12U)
#define CSR_CSI0_DPHY_L1_ASYNC_FIFO_CG_DIS_SHIFT         13U
#define CSR_CSI0_DPHY_L1_ASYNC_FIFO_CG_DIS_MASK          (0x1U << 13U)
#define CSR_CSI0_DPHY_L2_ASYNC_FIFO_CG_DIS_SHIFT         14U
#define CSR_CSI0_DPHY_L2_ASYNC_FIFO_CG_DIS_MASK          (0x1U << 14U)
#define RG_AFIFO_DUMMY_VALID_PREPARE_NUM_SHIFT           16U
#define RG_AFIFO_DUMMY_VALID_PREPARE_NUM_MASK            (0xfU << 16U)
#define RG_AFIFO_DUMMY_VALID_NUM_SHIFT                   20U
#define RG_AFIFO_DUMMY_VALID_NUM_MASK                    (0xfU << 20U)
#define AFIFO_DUMMY_VALID_GAP_NUM_SHIFT                  24U
#define AFIFO_DUMMY_VALID_GAP_NUM_MASK                   (0x3fU << 24U)
#define AFIFO_DUMMY_VALID_DESKEW_EN_SHIFT                30U
#define AFIFO_DUMMY_VALID_DESKEW_EN_MASK                 (0x1U << 30U)
#define CDPHY_RX_ASYM_AFIFO_CTRL_0                       0x0100U
#define L0_AFIFO_FLUSH_EN_SHIFT                          0U
#define L0_AFIFO_FLUSH_EN_MASK                           (0x1U << 0U)
#define L0_AFIFO_LRTE_DUMMY_VALID_EN_SHIFT               1U
#define L0_AFIFO_LRTE_DUMMY_VALID_EN_MASK                (0x1U << 1U)
#define L0_AFIFO_DUMMY_VALID_USE_FREQ_SHIFT              4U
#define L0_AFIFO_DUMMY_VALID_USE_FREQ_MASK               (0x1U << 4U)
#define L0_AFIFO_16BIT_EN_SHIFT                          5U
#define L0_AFIFO_16BIT_EN_MASK                           (0x1U << 5U)
#define L0_AFIFO_FLUSH_FILL_0_SHIFT                      6U
#define L0_AFIFO_FLUSH_FILL_0_MASK                       (0x1U << 6U)
#define L0_AFIFO_FLUSH_FLAG_CLEAR_SHIFT                  7U
#define L0_AFIFO_FLUSH_FLAG_CLEAR_MASK                   (0x1U << 7U)
#define L1_AFIFO_FLUSH_EN_SHIFT                          8U
#define L1_AFIFO_FLUSH_EN_MASK                           (0x1U << 8U)
#define L1_AFIFO_LRTE_DUMMY_VALID_EN_SHIFT               9U
#define L1_AFIFO_LRTE_DUMMY_VALID_EN_MASK                (0x1U << 9U)
#define L1_AFIFO_DUMMY_VALID_USE_FREQ_SHIFT              12U
#define L1_AFIFO_DUMMY_VALID_USE_FREQ_MASK               (0x1U << 12U)
#define L1_AFIFO_16BIT_EN_SHIFT                          13U
#define L1_AFIFO_16BIT_EN_MASK                           (0x1U << 13U)
#define L1_AFIFO_FLUSH_FILL_0_SHIFT                      14U
#define L1_AFIFO_FLUSH_FILL_0_MASK                       (0x1U << 14U)
#define L1_AFIFO_FLUSH_FLAG_CLEAR_SHIFT                  15U
#define L1_AFIFO_FLUSH_FLAG_CLEAR_MASK                   (0x1U << 15U)
#define L2_AFIFO_FLUSH_EN_SHIFT                          16U
#define L2_AFIFO_FLUSH_EN_MASK                           (0x1U << 16U)
#define L2_AFIFO_LRTE_DUMMY_VALID_EN_SHIFT               17U
#define L2_AFIFO_LRTE_DUMMY_VALID_EN_MASK                (0x1U << 17U)
#define L2_AFIFO_DUMMY_VALID_USE_FREQ_SHIFT              20U
#define L2_AFIFO_DUMMY_VALID_USE_FREQ_MASK               (0x1U << 20U)
#define L2_AFIFO_16BIT_EN_SHIFT                          21U
#define L2_AFIFO_16BIT_EN_MASK                           (0x1U << 21U)
#define L2_AFIFO_FLUSH_FILL_0_SHIFT                      22U
#define L2_AFIFO_FLUSH_FILL_0_MASK                       (0x1U << 22U)
#define L2_AFIFO_FLUSH_FLAG_CLEAR_SHIFT                  23U
#define L2_AFIFO_FLUSH_FLAG_CLEAR_MASK                   (0x1U << 23U)
#define RG_AFIFO_DPHY_REMPTY_GATED_EN_SHIFT              24U
#define RG_AFIFO_DPHY_REMPTY_GATED_EN_MASK               (0x1U << 24U)

/* ---- mtk_cam-seninf-csi0-dphy.h ---- */
#define DPHY_RX_LANE_EN                                  0x0000U
#define DPHY_RX_LC0_EN_SHIFT                             0U
#define DPHY_RX_LC0_EN_MASK                              (0x1U << 0U)
#define DPHY_RX_LC1_EN_SHIFT                             1U
#define DPHY_RX_LC1_EN_MASK                              (0x1U << 1U)
#define DPHY_RX_LD0_EN_SHIFT                             8U
#define DPHY_RX_LD0_EN_MASK                              (0x1U << 8U)
#define DPHY_RX_LD1_EN_SHIFT                             9U
#define DPHY_RX_LD1_EN_MASK                              (0x1U << 9U)
#define DPHY_RX_LD2_EN_SHIFT                             10U
#define DPHY_RX_LD2_EN_MASK                              (0x1U << 10U)
#define DPHY_RX_LD3_EN_SHIFT                             11U
#define DPHY_RX_LD3_EN_MASK                              (0x1U << 11U)
#define DPHY_RX_SW_RST_SHIFT                             31U
#define DPHY_RX_SW_RST_MASK                              (0x1U << 31U)
#define DPHY_RX_LANE_SELECT                              0x0004U
#define RG_DPHY_RX_LC0_SEL_SHIFT                         0U
#define RG_DPHY_RX_LC0_SEL_MASK                          (0x7U << 0U)
#define RG_DPHY_RX_LC1_SEL_SHIFT                         4U
#define RG_DPHY_RX_LC1_SEL_MASK                          (0x7U << 4U)
#define RG_DPHY_RX_LD0_SEL_SHIFT                         8U
#define RG_DPHY_RX_LD0_SEL_MASK                          (0x7U << 8U)
#define RG_DPHY_RX_LD1_SEL_SHIFT                         12U
#define RG_DPHY_RX_LD1_SEL_MASK                          (0x7U << 12U)
#define RG_DPHY_RX_LD2_SEL_SHIFT                         16U
#define RG_DPHY_RX_LD2_SEL_MASK                          (0x7U << 16U)
#define RG_DPHY_RX_LD3_SEL_SHIFT                         20U
#define RG_DPHY_RX_LD3_SEL_MASK                          (0x7U << 20U)
#define DPHY_RX_CK_DATA_MUX_EN_SHIFT                     31U
#define DPHY_RX_CK_DATA_MUX_EN_MASK                      (0x1U << 31U)
#define DPHY_RX_HS_RX_EN_SW                              0x0008U
#define RG_DPHY_RX_LC0_HSRX_EN_SW_SHIFT                  0U
#define RG_DPHY_RX_LC0_HSRX_EN_SW_MASK                   (0x1U << 0U)
#define RG_DPHY_RX_LC1_HSRX_EN_SW_SHIFT                  1U
#define RG_DPHY_RX_LC1_HSRX_EN_SW_MASK                   (0x1U << 1U)
#define RG_DPHY_RX_LD0_HSRX_EN_SW_SHIFT                  8U
#define RG_DPHY_RX_LD0_HSRX_EN_SW_MASK                   (0x1U << 8U)
#define RG_DPHY_RX_LD1_HSRX_EN_SW_SHIFT                  9U
#define RG_DPHY_RX_LD1_HSRX_EN_SW_MASK                   (0x1U << 9U)
#define RG_DPHY_RX_LD2_HSRX_EN_SW_SHIFT                  10U
#define RG_DPHY_RX_LD2_HSRX_EN_SW_MASK                   (0x1U << 10U)
#define RG_DPHY_RX_LD3_HSRX_EN_SW_SHIFT                  11U
#define RG_DPHY_RX_LD3_HSRX_EN_SW_MASK                   (0x1U << 11U)
#define RG_DPHY_PHY_PN_SWAP_EN_SHIFT                     12U
#define RG_DPHY_PHY_PN_SWAP_EN_MASK                      (0x3fU << 12U)
#define DPHY_RX_CLOCK_LANE0_HS_PARAMETER                 0x0010U
#define RG_DPHY_RX_LC0_HS_PREPARE_PARAMETER_SHIFT        0U
#define RG_DPHY_RX_LC0_HS_PREPARE_PARAMETER_MASK         (0xffU << 0U)
#define RG_DPHY_RX_LC0_HS_SETTLE_PARAMETER_SHIFT         16U
#define RG_DPHY_RX_LC0_HS_SETTLE_PARAMETER_MASK          (0xffU << 16U)
#define RG_DPHY_RX_LC0_HS_PREPARE_EN_SHIFT               28U
#define RG_DPHY_RX_LC0_HS_PREPARE_EN_MASK                (0x1U << 28U)
#define RG_DPHY_RX_LC0_HS_OPTION_SHIFT                   30U
#define RG_DPHY_RX_LC0_HS_OPTION_MASK                    (0x1U << 30U)
#define DPHY_RX_CLOCK_LANE1_HS_PARAMETER                 0x0014U
#define RG_DPHY_RX_LC1_HS_PREPARE_PARAMETER_SHIFT        0U
#define RG_DPHY_RX_LC1_HS_PREPARE_PARAMETER_MASK         (0xffU << 0U)
#define RG_DPHY_RX_LC1_HS_SETTLE_PARAMETER_SHIFT         16U
#define RG_DPHY_RX_LC1_HS_SETTLE_PARAMETER_MASK          (0xffU << 16U)
#define RG_DPHY_RX_LC1_HS_PREPARE_EN_SHIFT               28U
#define RG_DPHY_RX_LC1_HS_PREPARE_EN_MASK                (0x1U << 28U)
#define RG_DPHY_RX_LC1_HS_OPTION_SHIFT                   30U
#define RG_DPHY_RX_LC1_HS_OPTION_MASK                    (0x1U << 30U)
#define DPHY_RX_DATA_LANE0_HS_PARAMETER                  0x0020U
#define RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_PARAMETER_SHIFT 0U
#define RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_PARAMETER_MASK  (0xffU << 0U)
#define RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_PARAMETER_SHIFT   8U
#define RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_PARAMETER_MASK    (0x3ffU << 8U)
#define RG_CDPHY_RX_LD0_TRIO0_HS_SETTLE_PARAMETER_SHIFT  18U
#define RG_CDPHY_RX_LD0_TRIO0_HS_SETTLE_PARAMETER_MASK   (0xffU << 18U)
#define RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_EN_SHIFT        28U
#define RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_EN_MASK         (0x1U << 28U)
#define RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_EN_SHIFT          29U
#define RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_EN_MASK           (0x1U << 29U)
#define RG_CDPHY_RX_LD0_HS_LP00_START_EN_SHIFT           30U
#define RG_CDPHY_RX_LD0_HS_LP00_START_EN_MASK            (0x1U << 30U)
#define DPHY_RX_DATA_LANE1_HS_PARAMETER                  0x0024U
#define RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_PARAMETER_SHIFT 0U
#define RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_PARAMETER_MASK  (0xffU << 0U)
#define RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_PARAMETER_SHIFT   8U
#define RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_PARAMETER_MASK    (0x3ffU << 8U)
#define RG_CDPHY_RX_LD1_TRIO1_HS_SETTLE_PARAMETER_SHIFT  18U
#define RG_CDPHY_RX_LD1_TRIO1_HS_SETTLE_PARAMETER_MASK   (0xffU << 18U)
#define RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_EN_SHIFT        28U
#define RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_EN_MASK         (0x1U << 28U)
#define RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_EN_SHIFT          29U
#define RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_EN_MASK           (0x1U << 29U)
#define RG_CDPHY_RX_LD1_HS_LP00_START_EN_SHIFT           30U
#define RG_CDPHY_RX_LD1_HS_LP00_START_EN_MASK            (0x1U << 30U)
#define DPHY_RX_DATA_LANE2_HS_PARAMETER                  0x0028U
#define RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_PARAMETER_SHIFT 0U
#define RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_PARAMETER_MASK  (0xffU << 0U)
#define RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_PARAMETER_SHIFT   8U
#define RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_PARAMETER_MASK    (0x3ffU << 8U)
#define RG_CDPHY_RX_LD2_TRIO2_HS_SETTLE_PARAMETER_SHIFT  18U
#define RG_CDPHY_RX_LD2_TRIO2_HS_SETTLE_PARAMETER_MASK   (0xffU << 18U)
#define RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_EN_SHIFT        28U
#define RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_EN_MASK         (0x1U << 28U)
#define RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_EN_SHIFT          29U
#define RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_EN_MASK           (0x1U << 29U)
#define RG_CDPHY_RX_LD2_HS_LP00_START_EN_SHIFT           30U
#define RG_CDPHY_RX_LD2_HS_LP00_START_EN_MASK            (0x1U << 30U)
#define DPHY_RX_DATA_LANE3_HS_PARAMETER                  0x002cU
#define RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_PARAMETER_SHIFT 0U
#define RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_PARAMETER_MASK  (0xffU << 0U)
#define RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_PARAMETER_SHIFT   8U
#define RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_PARAMETER_MASK    (0x3ffU << 8U)
#define RG_CDPHY_RX_LD3_TRIO3_HS_SETTLE_PARAMETER_SHIFT  18U
#define RG_CDPHY_RX_LD3_TRIO3_HS_SETTLE_PARAMETER_MASK   (0xffU << 18U)
#define RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_EN_SHIFT        28U
#define RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_EN_MASK         (0x1U << 28U)
#define RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_EN_SHIFT          29U
#define RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_EN_MASK           (0x1U << 29U)
#define RG_CDPHY_RX_LD3_HS_LP00_START_EN_SHIFT           30U
#define RG_CDPHY_RX_LD3_HS_LP00_START_EN_MASK            (0x1U << 30U)
#define DPHY_RX_DESKEW_CTRL                              0x0050U
#define RG_DPHY_RX_DESKEW_INITIAL_SETUP_SHIFT            0U
#define RG_DPHY_RX_DESKEW_INITIAL_SETUP_MASK             (0xfU << 0U)
#define RG_DPHY_RX_DESKEW_OFFSET_SHIFT                   4U
#define RG_DPHY_RX_DESKEW_OFFSET_MASK                    (0xfU << 4U)
#define RG_DPHY_RX_DESKEW_EN_SHIFT                       8U
#define RG_DPHY_RX_DESKEW_EN_MASK                        (0x1U << 8U)
#define RG_DPHY_RX_DESKEW_CODE_UNIT_SEL_SHIFT            9U
#define RG_DPHY_RX_DESKEW_CODE_UNIT_SEL_MASK             (0x3U << 9U)
#define RG_DPHY_RX_DESKEW_DELAY_APPLY_OPT_SHIFT          11U
#define RG_DPHY_RX_DESKEW_DELAY_APPLY_OPT_MASK           (0x1U << 11U)
#define RG_DPHY_RX_DESKEW_ACC_MODE_SHIFT                 12U
#define RG_DPHY_RX_DESKEW_ACC_MODE_MASK                  (0xfU << 12U)
#define RG_DPHY_RX_DESKEW_APPLY_MODE_SHIFT               16U
#define RG_DPHY_RX_DESKEW_APPLY_MODE_MASK                (0xfU << 16U)
#define RG_DPHY_RX_DESKEW_LENGTH_SHIFT                   24U
#define RG_DPHY_RX_DESKEW_LENGTH_MASK                    (0x3fU << 24U)
#define DPHY_RX_DESKEW_LP11_IDLE_EN_SHIFT                30U
#define DPHY_RX_DESKEW_LP11_IDLE_EN_MASK                 (0x1U << 30U)
#define DPHY_RX_DESKEW_SW_RST_SHIFT                      31U
#define DPHY_RX_DESKEW_SW_RST_MASK                       (0x1U << 31U)
#define DPHY_RX_DESKEW_LANE0_CTRL                        0x0060U
#define DPHY_RX_DESKEW_L0_DELAY_EN_SHIFT                 0U
#define DPHY_RX_DESKEW_L0_DELAY_EN_MASK                  (0x1U << 0U)
#define RG_DPHY_RX_DESKEW_L0_DELAY_APPLY_SHIFT           1U
#define RG_DPHY_RX_DESKEW_L0_DELAY_APPLY_MASK            (0x1U << 1U)
#define RG_DPHY_RX_DESKEW_L0_DELAY_CODE_SHIFT            8U
#define RG_DPHY_RX_DESKEW_L0_DELAY_CODE_MASK             (0x3fU << 8U)
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_SHIFT              16U
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_MASK               (0x1U << 16U)
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_1DIR_ONLY_SHIFT    17U
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_1DIR_ONLY_MASK     (0x1U << 17U)
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_DELAY_CODE_CNT_SHIFT 20U
#define RG_DPHY_RX_DESKEW_L0_PERIODIC_DELAY_CODE_CNT_MASK (0xfU << 20U)
#define DPHY_RX_DESKEW_LANE1_CTRL                        0x0064U
#define DPHY_RX_DESKEW_L1_DELAY_EN_SHIFT                 0U
#define DPHY_RX_DESKEW_L1_DELAY_EN_MASK                  (0x1U << 0U)
#define RG_DPHY_RX_DESKEW_L1_DELAY_APPLY_SHIFT           1U
#define RG_DPHY_RX_DESKEW_L1_DELAY_APPLY_MASK            (0x1U << 1U)
#define RG_DPHY_RX_DESKEW_L1_DELAY_CODE_SHIFT            8U
#define RG_DPHY_RX_DESKEW_L1_DELAY_CODE_MASK             (0x3fU << 8U)
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_SHIFT              16U
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_MASK               (0x1U << 16U)
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_1DIR_ONLY_SHIFT    17U
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_1DIR_ONLY_MASK     (0x1U << 17U)
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_DELAY_CODE_CNT_SHIFT 20U
#define RG_DPHY_RX_DESKEW_L1_PERIODIC_DELAY_CODE_CNT_MASK (0xfU << 20U)
#define DPHY_RX_DESKEW_LANE2_CTRL                        0x0068U
#define DPHY_RX_DESKEW_L2_DELAY_EN_SHIFT                 0U
#define DPHY_RX_DESKEW_L2_DELAY_EN_MASK                  (0x1U << 0U)
#define RG_DPHY_RX_DESKEW_L2_DELAY_APPLY_SHIFT           1U
#define RG_DPHY_RX_DESKEW_L2_DELAY_APPLY_MASK            (0x1U << 1U)
#define RG_DPHY_RX_DESKEW_L2_DELAY_CODE_SHIFT            8U
#define RG_DPHY_RX_DESKEW_L2_DELAY_CODE_MASK             (0x3fU << 8U)
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_SHIFT              16U
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_MASK               (0x1U << 16U)
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_1DIR_ONLY_SHIFT    17U
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_1DIR_ONLY_MASK     (0x1U << 17U)
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_DELAY_CODE_CNT_SHIFT 20U
#define RG_DPHY_RX_DESKEW_L2_PERIODIC_DELAY_CODE_CNT_MASK (0xfU << 20U)
#define DPHY_RX_DESKEW_LANE3_CTRL                        0x006cU
#define DPHY_RX_DESKEW_L3_DELAY_EN_SHIFT                 0U
#define DPHY_RX_DESKEW_L3_DELAY_EN_MASK                  (0x1U << 0U)
#define RG_DPHY_RX_DESKEW_L3_DELAY_APPLY_SHIFT           1U
#define RG_DPHY_RX_DESKEW_L3_DELAY_APPLY_MASK            (0x1U << 1U)
#define RG_DPHY_RX_DESKEW_L3_DELAY_CODE_SHIFT            8U
#define RG_DPHY_RX_DESKEW_L3_DELAY_CODE_MASK             (0x3fU << 8U)
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_SHIFT              16U
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_MASK               (0x1U << 16U)
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_1DIR_ONLY_SHIFT    17U
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_1DIR_ONLY_MASK     (0x1U << 17U)
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_DELAY_CODE_CNT_SHIFT 20U
#define RG_DPHY_RX_DESKEW_L3_PERIODIC_DELAY_CODE_CNT_MASK (0xfU << 20U)
#define DPHY_RX_IRQ_EN                                   0x0094U
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L0_IRQ_EN_SHIFT       0U
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L0_IRQ_EN_MASK        (0x1U << 0U)
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L1_IRQ_EN_SHIFT       1U
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L1_IRQ_EN_MASK        (0x1U << 1U)
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L2_IRQ_EN_SHIFT       2U
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L2_IRQ_EN_MASK        (0x1U << 2U)
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L3_IRQ_EN_SHIFT       3U
#define RG_DPHY_RX_ERR_SOT_SYNC_HS_L3_IRQ_EN_MASK        (0x1U << 3U)
#define RG_DPHY_RX_DESKEW_IRQ_W1C_EN_SHIFT               30U
#define RG_DPHY_RX_DESKEW_IRQ_W1C_EN_MASK                (0x1U << 30U)
#define RG_DPHY_RX_IRQ_W1C_EN_SHIFT                      31U
#define RG_DPHY_RX_IRQ_W1C_EN_MASK                       (0x1U << 31U)
#define DPHY_RX_IRQ_CLR                                  0x0098U
#define RG_DPHY_RX_IRQ_CLR_SHIFT                         0U
#define RG_DPHY_RX_IRQ_CLR_MASK                          (0xffffffffU << 0U)
#define DPHY_RX_SPARE0                                   0x00f0U
#define RG_DPHY_RX_SPARE0_SHIFT                          0U
#define RG_DPHY_RX_SPARE0_MASK                           (0xffffffffU << 0U)
#define DPHY_RX_SPARE1                                   0x00f4U
#define RG_DPHY_RX_SPARE1_SHIFT                          0U
#define RG_DPHY_RX_SPARE1_MASK                           (0x3fU << 0U)
#define RG_POST_CNT_SHIFT                                6U
#define RG_POST_CNT_MASK                                 (0x3fU << 6U)
#define RG_DPHY_RX_SPARE0_2_SHIFT                        12U
#define RG_DPHY_RX_SPARE0_2_MASK                         (0xfffffU << 12U)
#define DPHY_DPHYV21_CTRL                                0x0180U
#define RG_DPHY_CAL_EN_SHIFT                             0U
#define RG_DPHY_CAL_EN_MASK                              (0x1U << 0U)
#define RG_DPHY_PREAMBLE_EN_SHIFT                        1U
#define RG_DPHY_PREAMBLE_EN_MASK                         (0x1U << 1U)
#define RG_HSIDLE_EN_SHIFT                               2U
#define RG_HSIDLE_EN_MASK                                (0x1U << 2U)
#define RG_DPHY_RX_SYNC_METH_SEL_SHIFT                   3U
#define RG_DPHY_RX_SYNC_METH_SEL_MASK                    (0x1U << 3U)
#define RG_DPHYALP_EN_SHIFT                              4U
#define RG_DPHYALP_EN_MASK                               (0x1U << 4U)
#define RG_DPHYALP_EN_SEL_SHIFT                          5U
#define RG_DPHYALP_EN_SEL_MASK                           (0x1U << 5U)
#define RG_DPHYALP_HSRX_EN_SEL_SHIFT                     6U
#define RG_DPHYALP_HSRX_EN_SEL_MASK                      (0x1U << 6U)
#define RG_DPHYALP_TRAIL_CNT_SHIFT                       8U
#define RG_DPHYALP_TRAIL_CNT_MASK                        (0xffU << 8U)
#define RG_DPHYALP_PKT_END_CNT_SHIFT                     16U
#define RG_DPHYALP_PKT_END_CNT_MASK                      (0xffU << 16U)
#define RG_DPHYALP_SETTLE_CNT_SHIFT                      24U
#define RG_DPHYALP_SETTLE_CNT_MASK                       (0xffU << 24U)

/* ---- mtk_cam-seninf-csi0-cphy.h ---- */
#define CPHY_RX_CTRL                                     0x0000U
#define CPHY_RX_TR0_LPRX_EN_SHIFT                        0U
#define CPHY_RX_TR0_LPRX_EN_MASK                         (0x1U << 0U)
#define CPHY_RX_TR1_LPRX_EN_SHIFT                        1U
#define CPHY_RX_TR1_LPRX_EN_MASK                         (0x1U << 1U)
#define CPHY_RX_TR2_LPRX_EN_SHIFT                        2U
#define CPHY_RX_TR2_LPRX_EN_MASK                         (0x1U << 2U)
#define CPHY_RX_TR3_LPRX_EN_SHIFT                        3U
#define CPHY_RX_TR3_LPRX_EN_MASK                         (0x1U << 3U)
#define CPHY_RX_TR0_HSRX_EN_SHIFT                        4U
#define CPHY_RX_TR0_HSRX_EN_MASK                         (0x1U << 4U)
#define CPHY_RX_TR1_HSRX_EN_SHIFT                        5U
#define CPHY_RX_TR1_HSRX_EN_MASK                         (0x1U << 5U)
#define CPHY_RX_TR2_HSRX_EN_SHIFT                        6U
#define CPHY_RX_TR2_HSRX_EN_MASK                         (0x1U << 6U)
#define CPHY_RX_TR3_HSRX_EN_SHIFT                        7U
#define CPHY_RX_TR3_HSRX_EN_MASK                         (0x1U << 7U)
#define CPHY_RX_TR0_BIST_EN_SHIFT                        16U
#define CPHY_RX_TR0_BIST_EN_MASK                         (0x1U << 16U)
#define CPHY_RX_TR1_BIST_EN_SHIFT                        17U
#define CPHY_RX_TR1_BIST_EN_MASK                         (0x1U << 17U)
#define CPHY_RX_TR2_BIST_EN_SHIFT                        18U
#define CPHY_RX_TR2_BIST_EN_MASK                         (0x1U << 18U)
#define CPHY_RX_TR3_BIST_EN_SHIFT                        19U
#define CPHY_RX_TR3_BIST_EN_MASK                         (0x1U << 19U)
#define CPHY_RX_DETECT_CTRL_POST                         0x0018U
#define RG_CPHY_RX_DETECT_7S_DIS_POST_SHIFT              0U
#define RG_CPHY_RX_DETECT_7S_DIS_POST_MASK               (0x1U << 0U)
#define RG_CPHY_RX_DATA_VALID_POST_EN_SHIFT              4U
#define RG_CPHY_RX_DATA_VALID_POST_EN_MASK               (0x1U << 4U)
#define RG_CPHY_RX_DETECT_7S_WORD_POST_SHIFT             8U
#define RG_CPHY_RX_DETECT_7S_WORD_POST_MASK              (0x1fffffU << 8U)
#define CPHY_RX_IRQ_EN                                   0x00f0U
#define RG_CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_EN_SHIFT      0U
#define RG_CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_EN_MASK       (0x1U << 0U)
#define RG_CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_EN_SHIFT      1U
#define RG_CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_EN_MASK       (0x1U << 1U)
#define RG_CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_EN_SHIFT      2U
#define RG_CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_EN_MASK       (0x1U << 2U)
#define RG_CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_EN_SHIFT      3U
#define RG_CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_EN_MASK       (0x1U << 3U)
#define RG_CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_EN_SHIFT  4U
#define RG_CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_EN_MASK   (0x1U << 4U)
#define RG_CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_EN_SHIFT  5U
#define RG_CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_EN_MASK   (0x1U << 5U)
#define RG_CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_EN_SHIFT  6U
#define RG_CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_EN_MASK   (0x1U << 6U)
#define RG_CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_EN_SHIFT  7U
#define RG_CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_EN_MASK   (0x1U << 7U)
#define RG_CPHY_RX_ERR_SOT_SEL_SHIFT                     8U
#define RG_CPHY_RX_ERR_SOT_SEL_MASK                      (0x1U << 8U)
#define RG_CPHY_RX_TR0_ERR_SYNC_HS_IRQ_EN_SHIFT          12U
#define RG_CPHY_RX_TR0_ERR_SYNC_HS_IRQ_EN_MASK           (0x1U << 12U)
#define RG_CPHY_RX_TR1_ERR_SYNC_HS_IRQ_EN_SHIFT          13U
#define RG_CPHY_RX_TR1_ERR_SYNC_HS_IRQ_EN_MASK           (0x1U << 13U)
#define RG_CPHY_RX_TR2_ERR_SYNC_HS_IRQ_EN_SHIFT          14U
#define RG_CPHY_RX_TR2_ERR_SYNC_HS_IRQ_EN_MASK           (0x1U << 14U)
#define RG_CPHY_RX_TR3_ERR_SYNC_HS_IRQ_EN_SHIFT          15U
#define RG_CPHY_RX_TR3_ERR_SYNC_HS_IRQ_EN_MASK           (0x1U << 15U)
#define RG_CPHY_RX_IRQ_W1C_EN_SHIFT                      31U
#define RG_CPHY_RX_IRQ_W1C_EN_MASK                       (0x1U << 31U)
#define CPHY_RX_IRQ_CLR                                  0x00f4U
#define CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_SHIFT            0U
#define CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_MASK             (0x1U << 0U)
#define CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_SHIFT            1U
#define CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_MASK             (0x1U << 1U)
#define CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_SHIFT            2U
#define CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_MASK             (0x1U << 2U)
#define CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_SHIFT            3U
#define CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_MASK             (0x1U << 3U)
#define CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_SHIFT        4U
#define CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_MASK         (0x1U << 4U)
#define CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_SHIFT        5U
#define CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_MASK         (0x1U << 5U)
#define CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_SHIFT        6U
#define CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_MASK         (0x1U << 6U)
#define CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_SHIFT        7U
#define CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_MASK         (0x1U << 7U)
#define CPHY_RX_TR0_ERR_SYNC_HS_IRQ_SHIFT                8U
#define CPHY_RX_TR0_ERR_SYNC_HS_IRQ_MASK                 (0x1U << 8U)
#define CPHY_RX_TR1_ERR_SYNC_HS_IRQ_SHIFT                9U
#define CPHY_RX_TR1_ERR_SYNC_HS_IRQ_MASK                 (0x1U << 9U)
#define CPHY_RX_TR2_ERR_SYNC_HS_IRQ_SHIFT                10U
#define CPHY_RX_TR2_ERR_SYNC_HS_IRQ_MASK                 (0x1U << 10U)
#define CPHY_RX_TR3_ERR_SYNC_HS_IRQ_SHIFT                11U
#define CPHY_RX_TR3_ERR_SYNC_HS_IRQ_MASK                 (0x1U << 11U)
#define CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_CLR_SHIFT        16U
#define CPHY_RX_TR0_ERR_SOT_SYNC_HS_IRQ_CLR_MASK         (0x1U << 16U)
#define CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_CLR_SHIFT        17U
#define CPHY_RX_TR1_ERR_SOT_SYNC_HS_IRQ_CLR_MASK         (0x1U << 17U)
#define CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_CLR_SHIFT        18U
#define CPHY_RX_TR2_ERR_SOT_SYNC_HS_IRQ_CLR_MASK         (0x1U << 18U)
#define CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_CLR_SHIFT        19U
#define CPHY_RX_TR3_ERR_SOT_SYNC_HS_IRQ_CLR_MASK         (0x1U << 19U)
#define CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_CLR_SHIFT    20U
#define CPHY_RX_TR0_DETECT_ESCAPE_PULSE_IRQ_CLR_MASK     (0x1U << 20U)
#define CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_CLR_SHIFT    21U
#define CPHY_RX_TR1_DETECT_ESCAPE_PULSE_IRQ_CLR_MASK     (0x1U << 21U)
#define CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_CLR_SHIFT    22U
#define CPHY_RX_TR2_DETECT_ESCAPE_PULSE_IRQ_CLR_MASK     (0x1U << 22U)
#define CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_CLR_SHIFT    23U
#define CPHY_RX_TR3_DETECT_ESCAPE_PULSE_IRQ_CLR_MASK     (0x1U << 23U)
#define CPHY_RX_TR0_ERR_SYNC_HS_IRQ_CLR_SHIFT            24U
#define CPHY_RX_TR0_ERR_SYNC_HS_IRQ_CLR_MASK             (0x1U << 24U)
#define CPHY_RX_TR1_ERR_SYNC_HS_IRQ_CLR_SHIFT            25U
#define CPHY_RX_TR1_ERR_SYNC_HS_IRQ_CLR_MASK             (0x1U << 25U)
#define CPHY_RX_TR2_ERR_SYNC_HS_IRQ_CLR_SHIFT            26U
#define CPHY_RX_TR2_ERR_SYNC_HS_IRQ_CLR_MASK             (0x1U << 26U)
#define CPHY_RX_TR3_ERR_SYNC_HS_IRQ_CLR_SHIFT            27U
#define CPHY_RX_TR3_ERR_SYNC_HS_IRQ_CLR_MASK             (0x1U << 27U)
#define CPHY_RX_STATE_CHK_EN                             0x0100U
#define CPHY_RX_STATE_CHK_EN_TRIO0_SHIFT                 0U
#define CPHY_RX_STATE_CHK_EN_TRIO0_MASK                  (0x1U << 0U)
#define CPHY_RX_STATE_CHK_EN_TRIO1_SHIFT                 1U
#define CPHY_RX_STATE_CHK_EN_TRIO1_MASK                  (0x1U << 1U)
#define CPHY_RX_STATE_CHK_EN_TRIO2_SHIFT                 2U
#define CPHY_RX_STATE_CHK_EN_TRIO2_MASK                  (0x1U << 2U)
#define CPHY_RX_STATE_CHK_EN_TRIO3_SHIFT                 3U
#define CPHY_RX_STATE_CHK_EN_TRIO3_MASK                  (0x1U << 3U)
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO0_SHIFT     8U
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO0_MASK      (0x1U << 8U)
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO1_SHIFT     9U
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO1_MASK      (0x1U << 9U)
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO2_SHIFT     10U
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO2_MASK      (0x1U << 10U)
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO3_SHIFT     11U
#define CPHY_RX_ERR_SOT_SYNC_HS_CNT_INIT_TRIO3_MASK      (0x1U << 11U)
#define RG_ALPOUT_MASK_SHIFT                             16U
#define RG_ALPOUT_MASK_MASK                              (0xffU << 16U)
#define RG_ALP_POS_DET_MASK_SHIFT                        24U
#define RG_ALP_POS_DET_MASK_MASK                         (0xffU << 24U)
#define CPHY_RX_CAL_ALP_CTRL                             0x0130U
#define RG_CPHY_CAL_EN_SHIFT                             0U
#define RG_CPHY_CAL_EN_MASK                              (0x1U << 0U)
#define RG_CPHY_ALP_EN_SHIFT                             1U
#define RG_CPHY_ALP_EN_MASK                              (0x1U << 1U)
#define RG_PREAMBLE_DET_SEL_SHIFT                        2U
#define RG_PREAMBLE_DET_SEL_MASK                         (0x1U << 2U)
#define RG_POST_VALID_OPT_SHIFT                          3U
#define RG_POST_VALID_OPT_MASK                           (0x1U << 3U)
#define RG_ALP_POS_DET_SEL_SHIFT                         4U
#define RG_ALP_POS_DET_SEL_MASK                          (0x1U << 4U)
#define RG_ALP_STOP_DET_EN_SHIFT                         5U
#define RG_ALP_STOP_DET_EN_MASK                          (0x1U << 5U)
#define RG_ALPOUT_MASK_ALP_SHIFT                         6U
#define RG_ALPOUT_MASK_ALP_MASK                          (0x1U << 6U)
#define RG_ALP_RX_EN_SEL_SHIFT                           7U
#define RG_ALP_RX_EN_SEL_MASK                            (0x1U << 7U)
#define RG_CPHY_SELCAL_PARAMETER_SHIFT                   8U
#define RG_CPHY_SELCAL_PARAMETER_MASK                    (0xffU << 8U)
#define RG_CPHY_ALP_SETTLE_PARAMETER_SHIFT               16U
#define RG_CPHY_ALP_SETTLE_PARAMETER_MASK                (0xffU << 16U)
#define RG_TR_PREAMBLE_DET_CNT_SHIFT                     24U
#define RG_TR_PREAMBLE_DET_CNT_MASK                      (0xffU << 24U)
#define CPHY_RX_INIT                                     0x0134U
#define RG_CPHY_CSI2_TINIT_CNT_SHIFT                     0U
#define RG_CPHY_CSI2_TINIT_CNT_MASK                      (0xfffffU << 0U)
#define RG_CPHY_CSI2_TINIT_CNT_EN_SHIFT                  23U
#define RG_CPHY_CSI2_TINIT_CNT_EN_MASK                   (0x1U << 23U)
#define RG_CPHY_ALP_HSRX_EN_SEL_SHIFT                    31U
#define RG_CPHY_ALP_HSRX_EN_SEL_MASK                     (0x1U << 31U)
#define CPHY_VALID_PIPE_EN                               0x0168U
#define CPHY_TRIO0_VALID_PIPE_EN_SHIFT                   0U
#define CPHY_TRIO0_VALID_PIPE_EN_MASK                    (0x1U << 0U)
#define CPHY_TRIO1_VALID_PIPE_EN_SHIFT                   1U
#define CPHY_TRIO1_VALID_PIPE_EN_MASK                    (0x1U << 1U)
#define CPHY_TRIO2_VALID_PIPE_EN_SHIFT                   2U
#define CPHY_TRIO2_VALID_PIPE_EN_MASK                    (0x1U << 2U)
#define CPHY_TRIO3_VALID_PIPE_EN_SHIFT                   3U
#define CPHY_TRIO3_VALID_PIPE_EN_MASK                    (0x1U << 3U)
#define CPHY_POST_ENCODE                                 0x0208U
#define CPHY_POST_ENCODE_EN_SHIFT                        0U
#define CPHY_POST_ENCODE_EN_MASK                         (0x1U << 0U)
#define CPHY_POST_REPLACE_EN_SHIFT                       1U
#define CPHY_POST_REPLACE_EN_MASK                        (0x1U << 1U)
#define CPHY_POST_REPLACE_CNT_SHIFT                      4U
#define CPHY_POST_REPLACE_CNT_MASK                       (0xfU << 4U)

/* ---- mtk_cam-seninf-csirx_mac_top.h ---- */
#define CSIRX_MAC_TOP_CTRL                               0x0000U
#define SENINF_TOP_SW_RST_SHIFT                          0U
#define SENINF_TOP_SW_RST_MASK                           (0x1U << 0U)
#define RG_8PIX_SHARE_16PIX_DATA_SHIFT                   16U
#define RG_8PIX_SHARE_16PIX_DATA_MASK                    (0x1U << 16U)
#define CSIRX_MAC_TOP_PHY_CTRL_CSI0                      0x0040U
#define PHY_SENINF_MUX0_DPHY_EN_SHIFT                    0U
#define PHY_SENINF_MUX0_DPHY_EN_MASK                     (0x1U << 0U)
#define PHY_SENINF_MUX0_CPHY_EN_SHIFT                    1U
#define PHY_SENINF_MUX0_CPHY_EN_MASK                     (0x1U << 1U)
#define RG_PHY_SENINF_MUX0_CPHY_MODE_SHIFT               8U
#define RG_PHY_SENINF_MUX0_CPHY_MODE_MASK                (0x3U << 8U)

/* ---- mtk_cam-seninf-csirx_mac_csi0.h ---- */
#define CSIRX_MAC_CSI2_EN                                0x0000U
#define CSI2_LANE0_EN_SHIFT                              0U
#define CSI2_LANE0_EN_MASK                               (0x1U << 0U)
#define CSI2_LANE1_EN_SHIFT                              1U
#define CSI2_LANE1_EN_MASK                               (0x1U << 1U)
#define CSI2_LANE2_EN_SHIFT                              2U
#define CSI2_LANE2_EN_MASK                               (0x1U << 2U)
#define CSI2_LANE3_EN_SHIFT                              3U
#define CSI2_LANE3_EN_MASK                               (0x1U << 3U)
#define CSIRX_MAC_CSI2_OPT                               0x0004U
#define RG_CSI2_CPHY_SEL_SHIFT                           0U
#define RG_CSI2_CPHY_SEL_MASK                            (0x1U << 0U)
#define RG_CSI2_ECC_EN_SHIFT                             1U
#define RG_CSI2_ECC_EN_MASK                              (0x1U << 1U)
#define RG_CSI2_B2P_EN_SHIFT                             2U
#define RG_CSI2_B2P_EN_MASK                              (0x1U << 2U)
#define RG_CSI2_GENERIC_LONG_PACKET_EN_SHIFT             3U
#define RG_CSI2_GENERIC_LONG_PACKET_EN_MASK              (0x1U << 3U)
#define RG_CSI2_IMG_PACKET_EN_SHIFT                      4U
#define RG_CSI2_IMG_PACKET_EN_MASK                       (0x1U << 4U)
#define RG_CSI2_SPEC_V2P0_SEL_SHIFT                      5U
#define RG_CSI2_SPEC_V2P0_SEL_MASK                       (0x1U << 5U)
#define RG_CSI2_DESCRAMBLE_EN_SHIFT                      6U
#define RG_CSI2_DESCRAMBLE_EN_MASK                       (0x1U << 6U)
#define RG_CSI2_MULTI_FRAME_VLD_EN_SHIFT                 7U
#define RG_CSI2_MULTI_FRAME_VLD_EN_MASK                  (0x1U << 7U)
#define RG_CSI2_VS_OUTPUT_MODE_SHIFT                     8U
#define RG_CSI2_VS_OUTPUT_MODE_MASK                      (0x1U << 8U)
#define RG_CSI2_VS_OUTPUT_LEN_SEL_SHIFT                  9U
#define RG_CSI2_VS_OUTPUT_LEN_SEL_MASK                   (0x1U << 9U)
#define RG_CSI2_VS_1T_SHIFT                              10U
#define RG_CSI2_VS_1T_MASK                               (0x1U << 10U)
#define RG_CSI2_8_16_PIXEL_SEL_SHIFT                     16U
#define RG_CSI2_8_16_PIXEL_SEL_MASK                      (0x1U << 16U)
#define RG_EXTDT_PIXEL_DOUBLE_SHIFT                      18U
#define RG_EXTDT_PIXEL_DOUBLE_MASK                       (0x1U << 18U)
#define RG_RAW8_PIXEL_DOUBLE_SHIFT                       19U
#define RG_RAW8_PIXEL_DOUBLE_MASK                        (0x1U << 19U)
#define RG_CSI2_EARLY_VSYNC_SHIFT                        20U
#define RG_CSI2_EARLY_VSYNC_MASK                         (0x1U << 20U)
#define CSIRX_MAC_CSI2_HDR_MODE_0                        0x0008U
#define RG_CSI2_HEADER_MODE_SHIFT                        0U
#define RG_CSI2_HEADER_MODE_MASK                         (0xffU << 0U)
#define RG_CSI2_HEADER_LEN_SHIFT                         8U
#define RG_CSI2_HEADER_LEN_MASK                          (0x7U << 8U)
#define CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL                 0x0010U
#define RG_CSI2_RESYNC_CYCLE_CNT_SHIFT                   0U
#define RG_CSI2_RESYNC_CYCLE_CNT_MASK                    (0x1fU << 0U)
#define RG_CSI2_RESYNC_CYCLE_CNT_OPT_SHIFT               8U
#define RG_CSI2_RESYNC_CYCLE_CNT_OPT_MASK                (0x1U << 8U)
#define RG_CSI2_RESYNC_DATAOUT_OPT_SHIFT                 9U
#define RG_CSI2_RESYNC_DATAOUT_OPT_MASK                  (0x1U << 9U)
#define RG_CSI2_RESYNC_BYPASS_SHIFT                      10U
#define RG_CSI2_RESYNC_BYPASS_MASK                       (0x1U << 10U)
#define RG_CSI2_RESYNC_LRTE_EN_SHIFT                     11U
#define RG_CSI2_RESYNC_LRTE_EN_MASK                      (0x1U << 11U)
#define RG_CSI2_RESYNC_DMY_EN_SHIFT                      12U
#define RG_CSI2_RESYNC_DMY_EN_MASK                       (0xfU << 12U)
#define RG_CSI2_RESYNC_DMY_CYCLE_SHIFT                   16U
#define RG_CSI2_RESYNC_DMY_CYCLE_MASK                    (0xfffU << 16U)
#define RG_CSI2_RESYNC_DMY_CNT_SHIFT                     28U
#define RG_CSI2_RESYNC_DMY_CNT_MASK                      (0xfU << 28U)
#define CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL2                0x0014U
#define RG_WC_DUMMY_VALID_EN_SHIFT                       0U
#define RG_WC_DUMMY_VALID_EN_MASK                        (0x1U << 0U)
#define RG_WC_DUMMY_VALID_DELAY_SHIFT                    1U
#define RG_WC_DUMMY_VALID_DELAY_MASK                     (0x7fU << 1U)
#define RG_WC_DUMMY_VALID_CNT_SHIFT                      8U
#define RG_WC_DUMMY_VALID_CNT_MASK                       (0xfU << 8U)
#define RG_WC_DUMMY_VALID_CNT_SW_SEL_SHIFT               12U
#define RG_WC_DUMMY_VALID_CNT_SW_SEL_MASK                (0x1U << 12U)
#define RG_RESYNC_LRTE_PKT_HSRST_SHIFT                   15U
#define RG_RESYNC_LRTE_PKT_HSRST_MASK                    (0x1U << 15U)
#define RG_RESYNC_LRTE_WC_DMY_OPTION_SHIFT               17U
#define RG_RESYNC_LRTE_WC_DMY_OPTION_MASK                (0x1U << 17U)
#define RG_RESYNC_LRTE_WPTR_LENGTH_SHIFT                 20U
#define RG_RESYNC_LRTE_WPTR_LENGTH_MASK                  (0x7U << 20U)
#define RG_CSI2_DESKEW_BYPASS_SHIFT                      24U
#define RG_CSI2_DESKEW_BYPASS_MASK                       (0x1U << 24U)
#define RG_CSI2_SYNC_INIT_DESKEW_EN_SHIFT                25U
#define RG_CSI2_SYNC_INIT_DESKEW_EN_MASK                 (0x1U << 25U)
#define RG_DISABLE_POST_ENCODE_SHIFT                     26U
#define RG_DISABLE_POST_ENCODE_MASK                      (0x1U << 26U)
#define RG_WC_DUMMY_VALID_DISCONTINUOUS_SHIFT            28U
#define RG_WC_DUMMY_VALID_DISCONTINUOUS_MASK             (0x1U << 28U)
#define CSIRX_MAC_CSI2_S0_DI_CTRL                        0x0020U
#define RG_CSI2_S0_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S0_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S0_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S0_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S0_VC_SEL_SHIFT                          8U
#define RG_CSI2_S0_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S0_DT_SEL_SHIFT                          16U
#define RG_CSI2_S0_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S1_DI_CTRL                        0x0024U
#define RG_CSI2_S1_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S1_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S1_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S1_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S1_VC_SEL_SHIFT                          8U
#define RG_CSI2_S1_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S1_DT_SEL_SHIFT                          16U
#define RG_CSI2_S1_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S2_DI_CTRL                        0x0028U
#define RG_CSI2_S2_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S2_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S2_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S2_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S2_VC_SEL_SHIFT                          8U
#define RG_CSI2_S2_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S2_DT_SEL_SHIFT                          16U
#define RG_CSI2_S2_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S3_DI_CTRL                        0x002cU
#define RG_CSI2_S3_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S3_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S3_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S3_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S3_VC_SEL_SHIFT                          8U
#define RG_CSI2_S3_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S3_DT_SEL_SHIFT                          16U
#define RG_CSI2_S3_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S4_DI_CTRL                        0x0030U
#define RG_CSI2_S4_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S4_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S4_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S4_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S4_VC_SEL_SHIFT                          8U
#define RG_CSI2_S4_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S4_DT_SEL_SHIFT                          16U
#define RG_CSI2_S4_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S5_DI_CTRL                        0x0034U
#define RG_CSI2_S5_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S5_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S5_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S5_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S5_VC_SEL_SHIFT                          8U
#define RG_CSI2_S5_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S5_DT_SEL_SHIFT                          16U
#define RG_CSI2_S5_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S6_DI_CTRL                        0x0038U
#define RG_CSI2_S6_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S6_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S6_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S6_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S6_VC_SEL_SHIFT                          8U
#define RG_CSI2_S6_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S6_DT_SEL_SHIFT                          16U
#define RG_CSI2_S6_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_S7_DI_CTRL                        0x003cU
#define RG_CSI2_S7_VC_INTERLEAVE_EN_SHIFT                0U
#define RG_CSI2_S7_VC_INTERLEAVE_EN_MASK                 (0x1U << 0U)
#define RG_CSI2_S7_DT_INTERLEAVE_MODE_SHIFT              4U
#define RG_CSI2_S7_DT_INTERLEAVE_MODE_MASK               (0x3U << 4U)
#define RG_CSI2_S7_VC_SEL_SHIFT                          8U
#define RG_CSI2_S7_VC_SEL_MASK                           (0x1fU << 8U)
#define RG_CSI2_S7_DT_SEL_SHIFT                          16U
#define RG_CSI2_S7_DT_SEL_MASK                           (0x3fU << 16U)
#define CSIRX_MAC_CSI2_IRQ_G1_STATUS                     0x00bcU
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L0_IRQ_SHIFT        0U
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L0_IRQ_MASK         (0x1U << 0U)
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L1_IRQ_SHIFT        1U
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L1_IRQ_MASK         (0x1U << 1U)
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L2_IRQ_SHIFT        2U
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L2_IRQ_MASK         (0x1U << 2U)
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L3_IRQ_SHIFT        3U
#define RO_CSI2_DESKEW_FIFO_OVERFLOW_L3_IRQ_MASK         (0x1U << 3U)
#define RO_CSI2_POST_DET_GATING_LANE0_IRQ_SHIFT          4U
#define RO_CSI2_POST_DET_GATING_LANE0_IRQ_MASK           (0x1U << 4U)
#define RO_CSI2_POST_DET_GATING_LANE1_IRQ_SHIFT          5U
#define RO_CSI2_POST_DET_GATING_LANE1_IRQ_MASK           (0x1U << 5U)
#define RO_CSI2_POST_DET_GATING_LANE2_IRQ_SHIFT          6U
#define RO_CSI2_POST_DET_GATING_LANE2_IRQ_MASK           (0x1U << 6U)
#define RO_CSI2_POST_DET_GATING_LANE3_IRQ_SHIFT          7U
#define RO_CSI2_POST_DET_GATING_LANE3_IRQ_MASK           (0x1U << 7U)
#define RO_CSI2_CHK_BIT_ERR_CNT_IRQ_SHIFT                8U
#define RO_CSI2_CHK_BIT_ERR_CNT_IRQ_MASK                 (0x1U << 8U)
#define RO_CSI2_B2P_WC_MISMATCH_IRQ_SHIFT                9U
#define RO_CSI2_B2P_WC_MISMATCH_IRQ_MASK                 (0x1U << 9U)
#define CSIRX_MAC_CSI2_IRQ_EN                            0x00c0U
#define RG_CSI2_ERR_FRAME_SYNC_IRQ_EN_SHIFT              0U
#define RG_CSI2_ERR_FRAME_SYNC_IRQ_EN_MASK               (0x1U << 0U)
#define RG_CSI2_ERR_ID_IRQ_EN_SHIFT                      1U
#define RG_CSI2_ERR_ID_IRQ_EN_MASK                       (0x1U << 1U)
#define RG_CSI2_ECC_NO_ERR_IRQ_EN_SHIFT                  2U
#define RG_CSI2_ECC_NO_ERR_IRQ_EN_MASK                   (0x1U << 2U)
#define RG_CSI2_ECC_ERR_CORRECTED_IRQ_EN_SHIFT           3U
#define RG_CSI2_ECC_ERR_CORRECTED_IRQ_EN_MASK            (0x1U << 3U)
#define RG_CSI2_ECC_ERR_DOUBLE_IRQ_EN_SHIFT              4U
#define RG_CSI2_ECC_ERR_DOUBLE_IRQ_EN_MASK               (0x1U << 4U)
#define RG_CSI2_CRC_CORRECT_IRQ_EN_SHIFT                 5U
#define RG_CSI2_CRC_CORRECT_IRQ_EN_MASK                  (0x1U << 5U)
#define RG_CSI2_CRC_ERR_IRQ_EN_SHIFT                     6U
#define RG_CSI2_CRC_ERR_IRQ_EN_MASK                      (0x1U << 6U)
#define RG_CSI2_ERR_MULTI_LANE_SYNC_IRQ_EN_SHIFT         7U
#define RG_CSI2_ERR_MULTI_LANE_SYNC_IRQ_EN_MASK          (0x1U << 7U)
#define RG_CSI2_FS_RECEIVE_IRQ_EN_SHIFT                  8U
#define RG_CSI2_FS_RECEIVE_IRQ_EN_MASK                   (0x1U << 8U)
#define RG_CSI2_FE_RECEIVE_IRQ_EN_SHIFT                  9U
#define RG_CSI2_FE_RECEIVE_IRQ_EN_MASK                   (0x1U << 9U)
#define RG_CSI2_LS_RECEIVE_IRQ_EN_SHIFT                  10U
#define RG_CSI2_LS_RECEIVE_IRQ_EN_MASK                   (0x1U << 10U)
#define RG_CSI2_LE_RECEIVE_IRQ_EN_SHIFT                  11U
#define RG_CSI2_LE_RECEIVE_IRQ_EN_MASK                   (0x1U << 11U)
#define RG_CSI2_GS_RECEIVE_IRQ_EN_SHIFT                  12U
#define RG_CSI2_GS_RECEIVE_IRQ_EN_MASK                   (0x1U << 12U)
#define RG_CSI2_ERR_LANE_RESYNC_IRQ_EN_SHIFT             13U
#define RG_CSI2_ERR_LANE_RESYNC_IRQ_EN_MASK              (0x1U << 13U)
#define RG_CSI2_LANE_MERGE_FIFO_AF_IRQ_EN_SHIFT          14U
#define RG_CSI2_LANE_MERGE_FIFO_AF_IRQ_EN_MASK           (0x1U << 14U)
#define RG_CSI2_HVSIZE_ERR_SET0_EN_SHIFT                 16U
#define RG_CSI2_HVSIZE_ERR_SET0_EN_MASK                  (0x1U << 16U)
#define RG_CSI2_HVSIZE_ERR_SET1_EN_SHIFT                 17U
#define RG_CSI2_HVSIZE_ERR_SET1_EN_MASK                  (0x1U << 17U)
#define RG_CSI2_HVSIZE_ERR_SET2_EN_SHIFT                 18U
#define RG_CSI2_HVSIZE_ERR_SET2_EN_MASK                  (0x1U << 18U)
#define RG_CSI2_HVSIZE_ERR_SET3_EN_SHIFT                 19U
#define RG_CSI2_HVSIZE_ERR_SET3_EN_MASK                  (0x1U << 19U)
#define RG_CSI2_HVSIZE_ERR_SET4_EN_SHIFT                 20U
#define RG_CSI2_HVSIZE_ERR_SET4_EN_MASK                  (0x1U << 20U)
#define RG_CSI2_HVSIZE_ERR_SET5_EN_SHIFT                 21U
#define RG_CSI2_HVSIZE_ERR_SET5_EN_MASK                  (0x1U << 21U)
#define RG_CSI2_CHK_IRQ_ECC_CRC_EN_SHIFT                 22U
#define RG_CSI2_CHK_IRQ_ECC_CRC_EN_MASK                  (0x1U << 22U)
#define RG_CSI2_CHK_FS_ERR_EN_SHIFT                      23U
#define RG_CSI2_CHK_FS_ERR_EN_MASK                       (0x1U << 23U)
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L0_IRQ_EN_SHIFT     24U
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L0_IRQ_EN_MASK      (0x1U << 24U)
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L1_IRQ_EN_SHIFT     25U
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L1_IRQ_EN_MASK      (0x1U << 25U)
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L2_IRQ_EN_SHIFT     26U
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L2_IRQ_EN_MASK      (0x1U << 26U)
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L3_IRQ_EN_SHIFT     27U
#define RG_CSI2_RESYNC_FIFO_OVERFLOW_L3_IRQ_EN_MASK      (0x1U << 27U)
#define RG_CSI2_ASYNC_FIFO_OVERRUN_IRQ_EN_SHIFT          28U
#define RG_CSI2_ASYNC_FIFO_OVERRUN_IRQ_EN_MASK           (0x1U << 28U)
#define RG_CSI2_RECEIVE_DATA_NOT_ENOUGH_IRQ_EN_SHIFT     29U
#define RG_CSI2_RECEIVE_DATA_NOT_ENOUGH_IRQ_EN_MASK      (0x1U << 29U)
#define RG_CSI2_ERR_FRAME_SYNC_SEP_EN_SHIFT              30U
#define RG_CSI2_ERR_FRAME_SYNC_SEP_EN_MASK               (0x1U << 30U)
#define RG_CSI2_IRQ_CLR_MODE_SHIFT                       31U
#define RG_CSI2_IRQ_CLR_MODE_MASK                        (0x1U << 31U)
#define CSIRX_MAC_CSI2_IRQ_STATUS                        0x00c8U
#define RO_CSI2_ERR_FRAME_SYNC_IRQ_SHIFT                 0U
#define RO_CSI2_ERR_FRAME_SYNC_IRQ_MASK                  (0x1U << 0U)
#define RO_CSI2_ERR_ID_IRQ_SHIFT                         1U
#define RO_CSI2_ERR_ID_IRQ_MASK                          (0x1U << 1U)
#define RO_CSI2_ECC_NO_ERR_IRQ_SHIFT                     2U
#define RO_CSI2_ECC_NO_ERR_IRQ_MASK                      (0x1U << 2U)
#define RO_CSI2_ECC_ERR_CORRECTED_IRQ_SHIFT              3U
#define RO_CSI2_ECC_ERR_CORRECTED_IRQ_MASK               (0x1U << 3U)
#define RO_CSI2_ECC_ERR_DOUBLE_IRQ_SHIFT                 4U
#define RO_CSI2_ECC_ERR_DOUBLE_IRQ_MASK                  (0x1U << 4U)
#define RO_CSI2_CRC_CORRECT_IRQ_SHIFT                    5U
#define RO_CSI2_CRC_CORRECT_IRQ_MASK                     (0x1U << 5U)
#define RO_CSI2_CRC_ERR_IRQ_SHIFT                        6U
#define RO_CSI2_CRC_ERR_IRQ_MASK                         (0x1U << 6U)
#define RO_CSI2_ERR_MULTI_LANE_SYNC_IRQ_SHIFT            7U
#define RO_CSI2_ERR_MULTI_LANE_SYNC_IRQ_MASK             (0x1U << 7U)
#define RO_CSI2_FS_RECEIVE_IRQ_SHIFT                     8U
#define RO_CSI2_FS_RECEIVE_IRQ_MASK                      (0x1U << 8U)
#define RO_CSI2_FE_RECEIVE_IRQ_SHIFT                     9U
#define RO_CSI2_FE_RECEIVE_IRQ_MASK                      (0x1U << 9U)
#define RO_CSI2_LS_RECEIVE_IRQ_SHIFT                     10U
#define RO_CSI2_LS_RECEIVE_IRQ_MASK                      (0x1U << 10U)
#define RO_CSI2_LE_RECEIVE_IRQ_SHIFT                     11U
#define RO_CSI2_LE_RECEIVE_IRQ_MASK                      (0x1U << 11U)
#define RO_CSI2_GS_RECEIVE_IRQ_SHIFT                     12U
#define RO_CSI2_GS_RECEIVE_IRQ_MASK                      (0x1U << 12U)
#define RO_CSI2_ERR_LANE_RESYNC_IRQ_SHIFT                13U
#define RO_CSI2_ERR_LANE_RESYNC_IRQ_MASK                 (0x1U << 13U)
#define RO_CSI2_LANE_MERGE_FIFO_AF_IRQ_SHIFT             14U
#define RO_CSI2_LANE_MERGE_FIFO_AF_IRQ_MASK              (0x1U << 14U)
#define RO_CSI2_HVSIZE_ERR_SET0_IRQ_SHIFT                16U
#define RO_CSI2_HVSIZE_ERR_SET0_IRQ_MASK                 (0x1U << 16U)
#define RO_CSI2_HVSIZE_ERR_SET1_IRQ_SHIFT                17U
#define RO_CSI2_HVSIZE_ERR_SET1_IRQ_MASK                 (0x1U << 17U)
#define RO_CSI2_HVSIZE_ERR_SET2_IRQ_SHIFT                18U
#define RO_CSI2_HVSIZE_ERR_SET2_IRQ_MASK                 (0x1U << 18U)
#define RO_CSI2_HVSIZE_ERR_SET3_IRQ_SHIFT                19U
#define RO_CSI2_HVSIZE_ERR_SET3_IRQ_MASK                 (0x1U << 19U)
#define RO_CSI2_HVSIZE_ERR_SET4_IRQ_SHIFT                20U
#define RO_CSI2_HVSIZE_ERR_SET4_IRQ_MASK                 (0x1U << 20U)
#define RO_CSI2_HVSIZE_ERR_SET5_IRQ_SHIFT                21U
#define RO_CSI2_HVSIZE_ERR_SET5_IRQ_MASK                 (0x1U << 21U)
#define RO_CSI2_CHK_ECC_CRC_IRQ_SHIFT                    22U
#define RO_CSI2_CHK_ECC_CRC_IRQ_MASK                     (0x1U << 22U)
#define RO_CSI2_CHK_FS_ERR_IRQ_SHIFT                     23U
#define RO_CSI2_CHK_FS_ERR_IRQ_MASK                      (0x1U << 23U)
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L0_IRQ_SHIFT        24U
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L0_IRQ_MASK         (0x1U << 24U)
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L1_IRQ_SHIFT        25U
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L1_IRQ_MASK         (0x1U << 25U)
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L2_IRQ_SHIFT        26U
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L2_IRQ_MASK         (0x1U << 26U)
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L3_IRQ_SHIFT        27U
#define RO_CSI2_RESYNC_FIFO_OVERFLOW_L3_IRQ_MASK         (0x1U << 27U)
#define RO_CSI2_ASYNC_FIFO_OVERRUN_IRQ_SHIFT             28U
#define RO_CSI2_ASYNC_FIFO_OVERRUN_IRQ_MASK              (0x1U << 28U)
#define RO_CSI2_RECEIVE_DATA_NOT_ENOUGH_IRQ_SHIFT        29U
#define RO_CSI2_RECEIVE_DATA_NOT_ENOUGH_IRQ_MASK         (0x1U << 29U)
#define WO_CSI2_ERR_FRAME_SYNC_SEP_IRQ_SHIFT             30U
#define WO_CSI2_ERR_FRAME_SYNC_SEP_IRQ_MASK              (0x1U << 30U)
#define CSIRX_MAC_CSI2_LINE_FRAME_NUM                    0x00d0U
#define RO_CSI2_LINE_NUM_SHIFT                           0U
#define RO_CSI2_LINE_NUM_MASK                            (0xffffU << 0U)
#define RO_CSI2_FRAME_NUM_SHIFT                          16U
#define RO_CSI2_FRAME_NUM_MASK                           (0xffffU << 16U)
#define CSIRX_MAC_CSI2_PACKET_STATUS                     0x00d4U
#define RO_CSI2_PACKET_DT_SHIFT                          0U
#define RO_CSI2_PACKET_DT_MASK                           (0x3fU << 0U)
#define RO_CSI2_PACKET_VC_SHIFT                          8U
#define RO_CSI2_PACKET_VC_MASK                           (0x1fU << 8U)
#define RO_CSI2_PACKET_WC_SHIFT                          16U
#define RO_CSI2_PACKET_WC_MASK                           (0xffffU << 16U)
#define CSIRX_MAC_CSI2_PACKET_CNT_STATUS                 0x00dcU
#define RO_CSI2_PACKET_CNT_SHIFT                         0U
#define RO_CSI2_PACKET_CNT_MASK                          (0xffffU << 0U)
#define RO_CSI2_PACKET_CNT_BUF_SHIFT                     16U
#define RO_CSI2_PACKET_CNT_BUF_MASK                      (0xffffU << 16U)
#define CSIRX_MAC_CSI2_DBG_CTRL                          0x00e0U
#define RG_CSI2_DBG_SEL_SHIFT                            0U
#define RG_CSI2_DBG_SEL_MASK                             (0xffU << 0U)
#define RG_CSI2_DBG_EN_SHIFT                             16U
#define RG_CSI2_DBG_EN_MASK                              (0x1U << 16U)
#define RG_CSI2_DBG_PACKET_CNT_EN_SHIFT                  17U
#define RG_CSI2_DBG_PACKET_CNT_EN_MASK                   (0x1U << 17U)
#define CSIRX_MAC_CSI2_R24USERDEF_DT                     0x0100U
#define RG_CSI2_RAW24LIKE_USERDEF_DT_SHIFT               0U
#define RG_CSI2_RAW24LIKE_USERDEF_DT_MASK                (0x3fU << 0U)
#define RG_CSI2_USERDEF_DT_EN_SHIFT                      8U
#define RG_CSI2_USERDEF_DT_EN_MASK                       (0x1U << 8U)
#define RG_ADAS_CTRL_WORD_EN_SHIFT                       16U
#define RG_ADAS_CTRL_WORD_EN_MASK                        (0x1U << 16U)
#define RG_USER_DEF_38_2_3F_EN_SHIFT                     17U
#define RG_USER_DEF_38_2_3F_EN_MASK                      (0x1U << 17U)
#define CSIRX_MAC_CSI2_DT0                               0x0104U
#define RG_CSI2_RAW10_DT_SHIFT                           0U
#define RG_CSI2_RAW10_DT_MASK                            (0x3fU << 0U)
#define RG_CSI2_RAW12_DT_SHIFT                           8U
#define RG_CSI2_RAW12_DT_MASK                            (0x3fU << 8U)
#define RG_CSI2_RAW14_DT_SHIFT                           16U
#define RG_CSI2_RAW14_DT_MASK                            (0x3fU << 16U)
#define RG_CSI2_RAW16_DT_SHIFT                           24U
#define RG_CSI2_RAW16_DT_MASK                            (0x3fU << 24U)
#define CSIRX_MAC_CSI2_DT1                               0x0108U
#define RG_CSI2_RAW20_DT_SHIFT                           0U
#define RG_CSI2_RAW20_DT_MASK                            (0x3fU << 0U)
#define RG_CSI2_MTK_RAW18_SHIFT                          6U
#define RG_CSI2_MTK_RAW18_MASK                           (0x1U << 6U)
#define RG_CSI2_YUV420_10_SHIFT                          8U
#define RG_CSI2_YUV420_10_MASK                           (0x3fU << 8U)
#define RG_CSI2_YUV420CSPS_10_SHIFT                      16U
#define RG_CSI2_YUV420CSPS_10_MASK                       (0x3fU << 16U)
#define RG_CSI2_YUV422_10_SHIFT                          24U
#define RG_CSI2_YUV422_10_MASK                           (0x3fU << 24U)
#define CSIRX_MAC_CSI2_FORCEDT0                          0x0110U
#define RG_FORCE_DT0_SHIFT                               0U
#define RG_FORCE_DT0_MASK                                (0x3fU << 0U)
#define RG_FORCE_DT0_SEL_SHIFT                           8U
#define RG_FORCE_DT0_SEL_MASK                            (0x7U << 8U)
#define RG_FORCE_DT0_EN_SHIFT                            12U
#define RG_FORCE_DT0_EN_MASK                             (0x1U << 12U)
#define RG_FORCE_DT1_SHIFT                               16U
#define RG_FORCE_DT1_MASK                                (0x3fU << 16U)
#define RG_FORCE_DT1_SEL_SHIFT                           24U
#define RG_FORCE_DT1_SEL_MASK                            (0x7U << 24U)
#define RG_FORCE_DT1_EN_SHIFT                            28U
#define RG_FORCE_DT1_EN_MASK                             (0x1U << 28U)
#define CSIRX_MAC_CSI2_FORCEDT1                          0x0114U
#define RG_FORCE_DT2_SHIFT                               0U
#define RG_FORCE_DT2_MASK                                (0x3fU << 0U)
#define RG_FORCE_DT2_SEL_SHIFT                           8U
#define RG_FORCE_DT2_SEL_MASK                            (0x7U << 8U)
#define RG_FORCE_DT2_EN_SHIFT                            12U
#define RG_FORCE_DT2_EN_MASK                             (0x1U << 12U)
#define RG_FORCE_DT3_SHIFT                               16U
#define RG_FORCE_DT3_MASK                                (0x3fU << 16U)
#define RG_FORCE_DT3_SEL_SHIFT                           24U
#define RG_FORCE_DT3_SEL_MASK                            (0x7U << 24U)
#define RG_FORCE_DT3_EN_SHIFT                            28U
#define RG_FORCE_DT3_EN_MASK                             (0x1U << 28U)
#define CSIRX_MAC_CSI2_FORCEDT2                          0x0118U
#define RG_SEQ_DT0_SHIFT                                 0U
#define RG_SEQ_DT0_MASK                                  (0x3fU << 0U)
#define RG_SEQ10_DT_EN_SHIFT                             7U
#define RG_SEQ10_DT_EN_MASK                              (0x1U << 7U)
#define RG_SEQ_DT1_SHIFT                                 8U
#define RG_SEQ_DT1_MASK                                  (0x3fU << 8U)
#define RG_SEQ12_DT_EN_SHIFT                             15U
#define RG_SEQ12_DT_EN_MASK                              (0x1U << 15U)
#define RG_SEQ_DT2_SHIFT                                 16U
#define RG_SEQ_DT2_MASK                                  (0x3fU << 16U)
#define RG_SEQ14_DT_EN_SHIFT                             22U
#define RG_SEQ14_DT_EN_MASK                              (0x1U << 22U)
#define RG_SEQ16_DT_EN_SHIFT                             23U
#define RG_SEQ16_DT_EN_MASK                              (0x1U << 23U)
#define RG_SEQ_DT3_SHIFT                                 24U
#define RG_SEQ_DT3_MASK                                  (0x3fU << 24U)
#define RG_SEQ_DT_38_TO_3F_EN_SHIFT                      30U
#define RG_SEQ_DT_38_TO_3F_EN_MASK                       (0x1U << 30U)
#define RG_SEQ_DT_30_TO_37_EN_SHIFT                      31U
#define RG_SEQ_DT_30_TO_37_EN_MASK                       (0x1U << 31U)
#define CSIRX_MAC_CSI2_SIZE_CHK_CTRL0                    0x0300U
#define RG_CSI2_CHK_VC_EN_SET0_SHIFT                     0U
#define RG_CSI2_CHK_VC_EN_SET0_MASK                      (0x1U << 0U)
#define RG_CSI2_CHK_DT_EN_SET0_SHIFT                     4U
#define RG_CSI2_CHK_DT_EN_SET0_MASK                      (0x1U << 4U)
#define RG_CSI2_CHK_VC_SEL_SET0_SHIFT                    8U
#define RG_CSI2_CHK_VC_SEL_SET0_MASK                     (0x1fU << 8U)
#define RG_CSI2_CHK_DT_SEL_SET0_SHIFT                    16U
#define RG_CSI2_CHK_DT_SEL_SET0_MASK                     (0x3fU << 16U)
#define RO_VSIZE_ERR_SET0_ST_SHIFT                       30U
#define RO_VSIZE_ERR_SET0_ST_MASK                        (0x1U << 30U)
#define RO_HSIZE_ERR_SET0_ST_SHIFT                       31U
#define RO_HSIZE_ERR_SET0_ST_MASK                        (0x1U << 31U)
#define CSIRX_MAC_CSI2_SIZE_CHK_EXP0                     0x0304U
#define RG_CSI2_CHK_EXPECT_HSIZE_SET0_SHIFT              0U
#define RG_CSI2_CHK_EXPECT_HSIZE_SET0_MASK               (0xffffU << 0U)
#define RG_CSI2_CHK_EXPECT_VSIZE_SET0_SHIFT              16U
#define RG_CSI2_CHK_EXPECT_VSIZE_SET0_MASK               (0xffffU << 16U)
#define CSIRX_MAC_CSI2_SIZE_CHK_RCV0                     0x0308U
#define RO_CSI2_CHK_RECEIVED_HSIZE_SET0_SHIFT            0U
#define RO_CSI2_CHK_RECEIVED_HSIZE_SET0_MASK             (0xffffU << 0U)
#define RO_CSI2_CHK_RECEIVED_VSIZE_SET0_SHIFT            16U
#define RO_CSI2_CHK_RECEIVED_VSIZE_SET0_MASK             (0xffffU << 16U)
#define CSIRX_MAC_CSI2_SIZE_CHK_ERRSIZE0                 0x030cU
#define RO_CSI2_CHK_ERR_HSIZE_SET0_SHIFT                 0U
#define RO_CSI2_CHK_ERR_HSIZE_SET0_MASK                  (0xffffU << 0U)
#define RO_CSI2_CHK_ERR_VSIZE_SET0_SHIFT                 16U
#define RO_CSI2_CHK_ERR_VSIZE_SET0_MASK                  (0xffffU << 16U)

#endif /* KLIMT_CAM_CSI_REGS_V0_2_H */
