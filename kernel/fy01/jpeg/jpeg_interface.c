/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Tiago Dong<tiago.dong@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */

#include "jpeg_common.h"
#include "jpeg_api.h"
#include "jpeg_drv.h"

jpeg_context_t *g_jpeg_context = NULL;

struct EncParaInfo {
	uint8_t HD;
	uint8_t HA;
	uint8_t QT;
	uint8_t NBlock;
	uint8_t V;
	uint8_t H;
};

struct EncCurInfo {
	uint8_t Format;
	struct EncParaInfo ParaInfo[4];
};

struct EncCurInfo Cur_Info[] = {
	{
		.Format = JPEG_FMT_YUV,
		{
			{ 0, 0, 0, 3, 2, 2 },
			{ 1, 1, 1, 0, 1, 1 },
			{ 1, 1, 1, 0, 1, 1 },
			{ 0, 0, 0, 0, 0, 0 },
		},
	},
	{
		.Format = JPEG_FMT_GRAY,
		{
			{ 0, 0, 0, 0, 1, 1 },
			{ 0, 0, 0, 0, 0, 0 },
			{ 0, 0, 0, 0, 0, 0 },
			{ 0, 0, 0, 0, 0, 0 },
		},
	},
};

static const uint8_t JPEG_Luma_Quantizer[64] = {
	0x10, 0x0b, 0x0a, 0x10, 0x18, 0x28, 0x33, 0x3d,
	0x0c, 0x0c, 0x0e, 0x13, 0x1a, 0x3a, 0x3c, 0x37,
	0x0e, 0x0d, 0x10, 0x18, 0x28, 0x39, 0x45, 0x38,
	0x0e, 0x11, 0x16, 0x1d, 0x33, 0x57, 0x50, 0x3e,
	0x12, 0x16, 0x25, 0x38, 0x44, 0x6d, 0x67, 0x4d,
	0x18, 0x23, 0x37, 0x40, 0x51, 0x68, 0x71, 0x5c,
	0x31, 0x40, 0x4e, 0x57, 0x67, 0x79, 0x78, 0x65,
	0x48, 0x5c, 0x5f, 0x62, 0x70, 0x64, 0x67, 0x63,
};

static const uint8_t JPEG_Chroma_Quantizer[64] = {
	0x11, 0x12, 0x18, 0x2f, 0x63, 0x63, 0x63, 0x63,
	0x12, 0x15, 0x1a, 0x42, 0x63, 0x63, 0x63, 0x63,
	0x18, 0x1a, 0x38, 0x63, 0x63, 0x63, 0x63, 0x63,
	0x2f, 0x42, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63,
	0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63,
	0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63,
	0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63,
	0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63,
};

uint32_t JPEG_ReadReg(uint32_t addr)
{
	return readl((const volatile void *)addr);
}

void JPEG_WriteReg(uint32_t addr, uint32_t val)
{
	writel(val, ((volatile void *)addr));
}

void JPEG_MakeTables(uint32_t Qfactor, uint8_t *LumaQTbl, uint8_t *ChromaQTbl)
{
	uint32_t i = 0;
	uint32_t LQ = 0;
	uint32_t CQ = 0;
	uint32_t factor = 0;
	uint32_t Q = 0;

	if ((!LumaQTbl) || (!ChromaQTbl)) {
		d_printk(DBG_INF_ERR, "JPEG_MakeTables fail : LumaQTbl %p, ChromaQTbl %p !\n", LumaQTbl, ChromaQTbl);
		return;
	}

	if (Qfactor < 1) {
		factor = 1;
	} else if (Qfactor > 99) {
		factor = 99;
	} else {
		factor = Qfactor;
	}

	if (Qfactor < 50) {
		Q = 5000 / factor;
	} else {
		Q = 200 - factor * 2;
	}

	for (i = 0; i < 64; i++) {
		LQ = (JPEG_Luma_Quantizer[i] * Q + 50) / 100;
		CQ = (JPEG_Chroma_Quantizer[i] * Q + 50) / 100;

		/* Limit the quantizers to 1 <= Qfactor <= 255 */
		if (LQ < 1) {
			LQ = 1;
		} else if (LQ > 255) {
			LQ = 255;
		}
		LumaQTbl[i] = (uint8_t)LQ;

		if (CQ < 1) {
			CQ = 1;
		} else if (CQ > 255) {
			CQ = 255;
		}
		ChromaQTbl[i] = (uint8_t)CQ;
	}
}

static void JPEG_CfgLumaQTbl(uint8_t *LumaQTbl)
{
	int cnt = 0;
	int x = 0, y = 0;
	uint32_t i = 0;
	uint8_t Luma_QTbl[8][8];
	uint8_t LumaQuantTable[64];

	if (!LumaQTbl) {
		d_printk(DBG_INF_ERR, "JPEG_CfgLumaQTbl fail : LumaQTbl %p !\n", LumaQTbl);
		return;
	}

	memcpy((void *)Luma_QTbl, (void *)LumaQTbl, sizeof(Luma_QTbl));
	memset((void *)LumaQuantTable, 0x00, sizeof(LumaQuantTable));
	for (cnt = 0; cnt < 8; cnt++) {
		if (cnt % 2 == 0) {
			for (x = cnt, y = 0; x >= 0; x--, y++) {
				LumaQuantTable[i] = Luma_QTbl[x][y];
				i++;
			}
		} else {
			for (x = 0, y = cnt; y >= 0; x++, y--) {
				LumaQuantTable[i] = Luma_QTbl[x][y];
				i++;
			}
		}
	}
	for (cnt = 6; cnt >= 0; cnt--) {
		if (cnt % 2 == 0) {
			for (x = 7, y = 7 - cnt; y <= 7; x--, y++) {
				LumaQuantTable[i] = Luma_QTbl[x][y];
				i++;
			}
		} else {
			for (x = 7 - cnt, y = 7; x <= 7; x++, y--) {
				LumaQuantTable[i] = Luma_QTbl[x][y];
				i++;
			}
		}
	}
	JPEG_SetLumaQMem((uint32_t *)LumaQuantTable);
}

static void JPEG_CfgChromaQTbl(uint8_t *ChromaQTbl)
{
	int cnt = 0;
	int x = 0, y = 0;
	uint32_t i = 0;
	uint8_t Chroma_QTbl[8][8];
	uint8_t ChromaQuantTable[64];

	if (!ChromaQTbl) {
		d_printk(DBG_INF_ERR, "JPEG_CfgChromaQTbl fail : ChromaQTbl %p !\n", ChromaQTbl);
		return;
	}

	memcpy((void *)Chroma_QTbl, (void *)ChromaQTbl, sizeof(Chroma_QTbl));
	memset((void *)ChromaQuantTable, 0x00, sizeof(ChromaQuantTable));
	for (cnt = 0; cnt < 8; cnt++) {
		if (cnt % 2 == 0) {
			for (x = cnt, y = 0; x >= 0; x--, y++) {
				ChromaQuantTable[i] = Chroma_QTbl[x][y];
				i++;
			}
		} else {
			for (x = 0, y = cnt; y >= 0; x++, y--) {
				ChromaQuantTable[i] = Chroma_QTbl[x][y];
				i++;
			}
		}
	}
	for (cnt = 6; cnt >= 0; cnt--) {
		if (cnt % 2 == 0) {
			for (x = 7, y = 7 - cnt; y <= 7; x--, y++) {
				ChromaQuantTable[i] = Chroma_QTbl[x][y];
				i++;
			}
		} else {
			for (x = 7 - cnt, y = 7; x <= 7; x++, y--) {
				ChromaQuantTable[i] = Chroma_QTbl[x][y];
				i++;
			}
		}
	}
	JPEG_SetChromaQMem((uint32_t *)ChromaQuantTable);
}

static int JPEG_CheckEncParam(struct EncParam *Enc_Param)
{
	int rtn = 0;

	if (!Enc_Param) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam fail : Enc_Param %p !\n", Enc_Param);
		rtn = -1;
		goto exit;
	}

	if ((Enc_Param->Luma_Addr == 0) || (Enc_Param->JPG_Addr == 0) ||
		(((Enc_Param->Luma_Addr) & (0xFF)) != 0) || (((Enc_Param->JPG_Addr) & (0xFF)) != 0)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Luma_Addr 0x%x, JPG_Addr 0x%x, need align 256byte.\n",
			Enc_Param->Luma_Addr, Enc_Param->JPG_Addr);
		rtn = -1;
		goto exit;
	}

	if (Enc_Param->Format == JPEG_FMT_YUV) {
		if ((Enc_Param->Chroma_Addr == 0) || (((Enc_Param->Chroma_Addr) & (0xFF)) != 0)) {
			d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Chroma_Addr 0x%x, need align 256byte.\n", Enc_Param->Chroma_Addr);
			rtn = -1;
			goto exit;
		}
	}

	if ((Enc_Param->Format != JPEG_FMT_YUV) && (Enc_Param->Format != JPEG_FMT_GRAY)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam: Not support Format %d !\n", Enc_Param->Format);
		rtn = -1;
		goto exit;
	}

	if ((Enc_Param->Img_Roi.W == 0) || (Enc_Param->Img_Roi.H == 0) ||
		(Enc_Param->Img_Size.W == 0) || (Enc_Param->Img_Size.H == 0) || (Enc_Param->Stride == 0)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Img_Roi(%d, %d), Img_Size(%d, %d), Stride %d\n",
			Enc_Param->Img_Roi.W, Enc_Param->Img_Roi.H,
			Enc_Param->Img_Size.W, Enc_Param->Img_Size.H, Enc_Param->Stride);
		rtn = -1;
		goto exit;
	}

	if (((Enc_Param->Img_Roi.X % 2) != 0) || ((Enc_Param->Img_Roi.Y % 2) != 0) ||
		((Enc_Param->Img_Roi.W % 2) != 0) || ((Enc_Param->Img_Roi.H % 2) != 0) ||
		((Enc_Param->Img_Size.W % 2) != 0) || ((Enc_Param->Img_Size.H % 2) != 0) || ((Enc_Param->Stride % 2) != 0)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Img_Roi(%d, %d, %d, %d), Img_Size(%d, %d), Stride %d\n",
			Enc_Param->Img_Roi.X, Enc_Param->Img_Roi.Y, Enc_Param->Img_Roi.W, Enc_Param->Img_Roi.H,
			Enc_Param->Img_Size.W, Enc_Param->Img_Size.H, Enc_Param->Stride);
		rtn = -1;
		goto exit;
	}

	if (Enc_Param->Img_Size.W > Enc_Param->Stride) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Img_Size(%d, %d), Stride %d\n",
			Enc_Param->Img_Size.W, Enc_Param->Img_Size.H, Enc_Param->Stride);
		rtn = -1;
		goto exit;
	}

	d_printk(DBG_INF_DEBUG, "JPEG_CheckEncParam: Img_Roi(%d, %d)\n", Enc_Param->Img_Roi.W, Enc_Param->Img_Roi.H);
	if (((Enc_Param->Img_Roi.X + Enc_Param->Img_Roi.W) > Enc_Param->Img_Size.W) ||
		((Enc_Param->Img_Roi.Y + Enc_Param->Img_Roi.H) > Enc_Param->Img_Size.H)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Img_Size(%d, %d), Img_Roi(%d, %d, %d, %d)\n",
			Enc_Param->Img_Size.W, Enc_Param->Img_Size.H,
			Enc_Param->Img_Roi.X, Enc_Param->Img_Roi.Y, Enc_Param->Img_Roi.W, Enc_Param->Img_Roi.H);
		rtn = -1;
		goto exit;
	}

	if (Enc_Param->ScanMode == 0) {
		if ((ALIGN_TO(Enc_Param->Img_Roi.W, 16) != Enc_Param->Img_Roi.W) ||
			(ALIGN_TO(Enc_Param->Img_Roi.H, 16) != Enc_Param->Img_Roi.H)) {
			d_printk(DBG_INF_ERR, "JPEG_CheckEncParam Err: Img_Roi(%d, %d)\n", Enc_Param->Img_Roi.W, Enc_Param->Img_Roi.H);
			rtn = -1;
			goto exit;
		}
	}

exit:
	return rtn;
}

static int JPEG_SetEncParam(struct EncParam *Enc_Param)
{
	int rtn = 0;
	uint32_t reg = 0;
	uint32_t Y_Addr = 0, UV_Addr = 0;
	uint32_t NMCU = 0;
	uint8_t Nf = 0, Colspctype = 0, Ns = 0, HdrEn = 1;
	uint8_t LumaQTbl[8][8];
	uint8_t ChromaQTbl[8][8];
	uint16_t Width = 0, Height = 0, PicWidthBlk = 0, PicHeightBlk = 0;
	struct EncCurInfo CurInfo;

	if (!Enc_Param) {
		d_printk(DBG_INF_ERR, "JPEG_SetEncParam fail : Enc_Param %p !\n", Enc_Param);
		rtn = -1;
		goto exit;
	}

	rtn = JPEG_CheckEncParam(Enc_Param);
	if (rtn) {
		d_printk(DBG_INF_ERR, "========JPEG_SetEncParam: Check EncParam fail !\n");
		rtn = -1;
		goto exit;
	}

	//reg1
	if (Enc_Param->Format == JPEG_FMT_YUV) {
		Nf = 2;
		Colspctype = 1;
		Ns = 2;
	} else if (Enc_Param->Format == JPEG_FMT_GRAY) {
		Nf = 0;
		Colspctype = 0;
		Ns = 0;
	}
	if ((Enc_Param->DcmpEn == 0) && (Enc_Param->ScanMode != 0) &&
		((Enc_Param->RotateCfg == 1) || (Enc_Param->RotateCfg == 3))) {
		Height = Enc_Param->Img_Roi.W;
	} else {
		Height = Enc_Param->Img_Roi.H;
	}
	reg = Nf | (Enc_Param->EcsEn << 2) | (Colspctype << 4) | (Ns << 6) | (HdrEn << 8) |
			(Enc_Param->ByteMode << 12) | (Enc_Param->DcmpEn << 15) | (Height << 16);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg1 = 0x%08x\n", reg);
	JPEG_SetReg1(reg);

	//reg2
	if (Enc_Param->Format == JPEG_FMT_YUV) {
		NMCU = ((Enc_Param->Img_Roi.W + 15) / 16) * ((Enc_Param->Img_Roi.H + 15) / 16) - 1;
	} else if (Enc_Param->Format == JPEG_FMT_GRAY) {
		NMCU = ((Enc_Param->Img_Roi.W + 7) / 8) * ((Enc_Param->Img_Roi.H + 7) / 8) - 1;
	}
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: NMCU = 0x%08x\n", NMCU);
	JPEG_SetNMCU(NMCU);

	//reg3
	if ((Enc_Param->DcmpEn == 0) && (Enc_Param->ScanMode != 0) &&
		((Enc_Param->RotateCfg == 1) || (Enc_Param->RotateCfg == 3))) {
		Width = Enc_Param->Img_Roi.H;
	} else {
		Width = Enc_Param->Img_Roi.W;
	}
	reg = Enc_Param->NRST | (Width << 16);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg3 = 0x%08x\n", reg);
	JPEG_SetReg3(reg);

	//reg4
	memset((void *)&CurInfo, 0x00, sizeof(CurInfo));
	if (Enc_Param->Format == JPEG_FMT_YUV) {
		memcpy((void *)&CurInfo, (void *)&Cur_Info[0], sizeof(CurInfo));
	} else if (Enc_Param->Format == JPEG_FMT_GRAY) {
		memcpy((void *)&CurInfo, (void *)&Cur_Info[1], sizeof(CurInfo));
	}
	reg = CurInfo.ParaInfo[0].HD | (CurInfo.ParaInfo[0].HA << 1) | (CurInfo.ParaInfo[0].QT << 2) |
			(CurInfo.ParaInfo[0].NBlock << 4) | (CurInfo.ParaInfo[0].V << 8) | (CurInfo.ParaInfo[0].H << 12);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg4 = 0x%08x\n", reg);
	JPEG_SetReg4(reg);

	//reg5
	reg = CurInfo.ParaInfo[1].HD | (CurInfo.ParaInfo[1].HA << 1) | (CurInfo.ParaInfo[1].QT << 2) |
			(CurInfo.ParaInfo[1].NBlock << 4) | (CurInfo.ParaInfo[1].V << 8) | (CurInfo.ParaInfo[1].H << 12);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg5 = 0x%08x\n", reg);
	JPEG_SetReg5(reg);

	//reg6
	reg = CurInfo.ParaInfo[2].HD | (CurInfo.ParaInfo[2].HA << 1) | (CurInfo.ParaInfo[2].QT << 2) |
			(CurInfo.ParaInfo[2].NBlock << 4) | (CurInfo.ParaInfo[2].V << 8) | (CurInfo.ParaInfo[2].H << 12);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg6 = 0x%08x\n", reg);
	JPEG_SetReg6(reg);

	//reg8
	Y_Addr = Enc_Param->Luma_Addr + (Enc_Param->Stride * Enc_Param->Img_Roi.Y + Enc_Param->Img_Roi.X);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: Luma_Addr = 0x%x, Y_Addr = 0x%x\n", Enc_Param->Luma_Addr, Y_Addr);
	JPEG_SetCurLumaOffset(Y_Addr);

	//reg9
	if (Enc_Param->Format == JPEG_FMT_YUV) {
		UV_Addr = Enc_Param->Chroma_Addr + (Enc_Param->Stride * Enc_Param->Img_Roi.Y / 2 + Enc_Param->Img_Roi.X);
		d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: Chroma_Addr = 0x%x, UV_Addr = 0x%x\n", Enc_Param->Chroma_Addr, UV_Addr);
		JPEG_SetCurChromaOffset(UV_Addr);
	}

	//STMAddr0
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: JPG_Addr = 0x%x\n", Enc_Param->JPG_Addr);
	JPEG_SetSTMAddr0(Enc_Param->JPG_Addr);
	JPEG_SetSTMAddr1(Enc_Param->JPG_Addr);

	//Buff0Size
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: JPG_BufSize = 0x%x\n", Enc_Param->JPG_BufSize);
	JPEG_SetBuff0Size(Enc_Param->JPG_BufSize);
	JPEG_SetBuff1Size(Enc_Param->JPG_BufSize);

	//reg10
	if (Enc_Param->ScanMode == 0) {
		PicWidthBlk = (Enc_Param->Img_Roi.W / 16) - 1;
		PicHeightBlk = Enc_Param->Img_Roi.H / 16;
		reg = PicWidthBlk | (PicHeightBlk << 16);
		d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg10 = 0x%08x\n", reg);
		JPEG_SetReg10(reg);
	}

	//reg11
	reg = (Enc_Param->ScanMode << 4) | (Enc_Param->RotateCfg << 8) | (Enc_Param->Stride << 16);
	d_printk(DBG_INF_DEBUG, "JPEG_SetEncParam: reg11 = 0x%08x\n", reg);
	JPEG_SetReg11(reg);

	JPEG_SetMbRateCtrl(0);

	memset((void *)LumaQTbl, 0x00, sizeof(LumaQTbl));
	memset((void *)ChromaQTbl, 0x00, sizeof(ChromaQTbl));
	if ((Enc_Param->Qfactor >= 128) && (Enc_Param->Qfactor <= 256)) {
		JPEG_CfgLumaQTbl((uint8_t *)Enc_Param->LumaQTbl);
		JPEG_CfgChromaQTbl((uint8_t *)Enc_Param->ChromaQTbl);
	} else {
		JPEG_MakeTables(Enc_Param->Qfactor, (uint8_t *)LumaQTbl, (uint8_t *)ChromaQTbl);
		JPEG_CfgLumaQTbl((uint8_t *)LumaQTbl);
		JPEG_CfgChromaQTbl((uint8_t *)ChromaQTbl);
	}
	JPEG_SetDHTMem();
	JPEG_SetHuffEnc();

exit:
	return rtn;
}

static int JPEG_CheckDecParam(struct DecParam *Dec_Param)
{
	int rtn = 0;

	if (!Dec_Param) {
		d_printk(DBG_INF_ERR, "JPEG_CheckDecParam fail : Dec_Param %p !\n", Dec_Param);
		rtn = -1;
		goto exit;
	}

	if ((Dec_Param->JPG_Addr == 0) || (Dec_Param->Luma_Addr == 0) ||
		(((Dec_Param->JPG_Addr) & (0xFF)) != 0) || (((Dec_Param->Luma_Addr) & (0xFF)) != 0)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckDecParam Err: JPG_Addr 0x%x, Luma_Addr 0x%x, need align 256byte.\n",
			Dec_Param->JPG_Addr, Dec_Param->Luma_Addr);
		rtn = -1;
		goto exit;
	}

	if (Dec_Param->Format == JPEG_FMT_YUV) {
		if ((Dec_Param->Chroma_Addr == 0) || (((Dec_Param->Chroma_Addr) & (0xFF)) != 0)) {
			d_printk(DBG_INF_ERR, "JPEG_CheckDecParam Err: Chroma_Addr 0x%x, need align 256byte.\n", Dec_Param->Chroma_Addr);
			rtn = -1;
			goto exit;
		}
	}

	if ((Dec_Param->Format != JPEG_FMT_YUV) && (Dec_Param->Format != JPEG_FMT_GRAY)) {
		d_printk(DBG_INF_ERR, "JPEG_CheckDecParam: Not support Format %d !\n", Dec_Param->Format);
		rtn = -1;
		goto exit;
	}

exit:
	return rtn;
}

static int JPEG_SetDecParam(struct DecParam *Dec_Param)
{
	int rtn = 0;
	uint32_t reg = 0;
	uint8_t Nf = 0;

	if (!Dec_Param) {
		d_printk(DBG_INF_ERR, "JPEG_SetDecParam fail : Dec_Param %p !\n", Dec_Param);
		rtn = -1;
		goto exit;
	}

	rtn = JPEG_CheckDecParam(Dec_Param);
	if (rtn) {
		d_printk(DBG_INF_ERR, "========JPEG_SetDecParam: Check DecParam fail !\n");
		rtn = -1;
		goto exit;
	}

	//reg8
	d_printk(DBG_INF_DEBUG, "JPEG_SetDecParam: JPG_Addr = 0x%x\n", Dec_Param->JPG_Addr);
	JPEG_SetCurLumaOffset(Dec_Param->JPG_Addr);

	//STMAddr0
	d_printk(DBG_INF_DEBUG, "JPEG_SetDecParam: Luma_Addr = 0x%x\n", Dec_Param->Luma_Addr);
	JPEG_SetSTMAddr0(Dec_Param->Luma_Addr);

	//reg9
	if (Dec_Param->Format == JPEG_FMT_YUV) {
		d_printk(DBG_INF_DEBUG, "JPEG_SetDecParam: Chroma_Addr = 0x%x\n", Dec_Param->Chroma_Addr);
		JPEG_SetCurChromaOffset(Dec_Param->Chroma_Addr);
	}

	JPEG_SetMbRateCtrl(0x00008001);

	//reg1
	if (Dec_Param->Format == JPEG_FMT_YUV) {
		Nf = 2;
	} else if (Dec_Param->Format == JPEG_FMT_GRAY) {
		Nf = 0;
	}
	reg = Nf | (Dec_Param->DecEn << 3);
	d_printk(DBG_INF_DEBUG, "JPEG_SetDecParam: reg1 = 0x%08x\n", reg);
	JPEG_SetReg1(reg);

exit:
	return rtn;
}

irqreturn_t JPEG_Irq_Handler(int irq, void *priv)
{
	int irqs = 0;
	jpeg_context_t *handle = JPEG_Get_Context();

	irqs = JPEG_GetIntStatus();
	if (!(irqs & 0x1)) {
		return IRQ_NONE;
	}
	JPEG_SetIntClear();
	if (handle != NULL) {
		complete(&handle->irq_done);
	}

	return IRQ_HANDLED;
}

static int JPEG_Module_Reset(void)
{
	int rtn = 0;
	jpeg_context_t *handle = JPEG_Get_Context();

	if (!handle) {
		printk("JPEG_Module_Reset fail : handle %p !\n", handle);
		rtn = -1;
		goto exit;
	}

	rtn = regmap_update_bits(handle->vdu_ahb_reg, JPEG_SOFT_RESET, (1 << 4), (1 << 4));
	if (rtn) {
		printk("jpeg module reset fail !\n");
		rtn = -1;
		goto exit;
	}
	rtn = regmap_update_bits(handle->vdu_ahb_reg, JPEG_SOFT_RESET, (1 << 4), ~(1 << 4));
	if (rtn) {
		printk("jpeg module reset fail !\n");
		rtn = -1;
		goto exit;
	}

exit:
	return rtn;
}

static void JPEG_Clk_Down(void)
{
	jpeg_context_t *handle = JPEG_Get_Context();

	if (!handle) {
		printk("JPEG_Clk_Down fail : handle %p !\n", handle);
		return;
	}

	clk_disable_unprepare(handle->vdu_jpeg_clk);
}

static int JPEG_Clk_On(void)
{
	int rtn = 0;
	jpeg_context_t *handle = JPEG_Get_Context();

	if (!handle) {
		printk("JPEG_Clk_On fail : handle %p !\n", handle);
		rtn = -1;
		goto exit;
	}

	rtn = clk_prepare_enable(handle->vdu_jpeg_clk);
	if (rtn) {
		printk("jpeg clk_prepare_enable fail !\n");
		rtn = -1;
		goto exit;
	}

	JPEG_Module_Reset();

exit:
	return rtn;
}

void *JPEG_Create_Handle(void)
{
	jpeg_context_t *handle = NULL;

	handle = (jpeg_context_t *)kmalloc(sizeof(*handle), GFP_KERNEL);
	if (NULL == handle) {
		d_printk(DBG_INF_ERR, "fail to kmalloc jpeg context !\n");
		return NULL;
	}
	printk("JPEG_Create_Handle: ==== %p (0x%x) ====\n", handle, sizeof(*handle));
	memset((void *)handle, 0x00, sizeof(*handle));

	return (void *)handle;
}

void JPEG_Destroy_Handle(void)
{
	jpeg_context_t *handle = JPEG_Get_Context();

	printk("JPEG_Destroy_Handle\n");
	if (NULL != handle) {
		kfree(handle);
		handle = NULL;
	}
}

void JPEG_Set_Context(jpeg_context_t *jpeg_context)
{
	g_jpeg_context = jpeg_context;
	printk("JPEG_Set_Context: jpeg_context %p !\n", jpeg_context);
}

jpeg_context_t *JPEG_Get_Context(void)
{
	return (jpeg_context_t *)g_jpeg_context;
}

int JPEG_Init(void)
{
	int rtn = 0;
	jpeg_context_t *handle = JPEG_Get_Context();

	if (!handle) {
		printk("JPEG_Init fail : handle %p !\n", handle);
		return -1;
	}

	printk("JPEG_Init: init_cnt %d\n", handle->init_cnt);
	mutex_lock(&handle->jpeg_mutex);
	handle->init_cnt++;
	if (handle->init_cnt == 1) {
		init_completion(&handle->irq_done);
		rtn = JPEG_Clk_On();
		if (rtn) {
			printk("JPEG_Clk_On fail !\n");
			rtn = -1;
			goto exit;
		}
	}
	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Init);

int JPEG_Enc(struct EncParam *Enc_Param, uint32_t *JPG_Size)
{
	int rtn = 0;
	uint32_t val = 0;
	struct EncParam EncPara;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (!Enc_Param) || (!JPG_Size)) {
		d_printk(DBG_INF_ERR, "JPEG_Enc fail : handle %p, Enc_Param %p, JPG_Size %p !\n", handle, Enc_Param, JPG_Size);
		return -1;
	}

	d_printk(DBG_INF_DEBUG, "JPEG_Enc\n");
	memset((void *)&EncPara, 0x00, sizeof(EncPara));

	mutex_lock(&handle->jpeg_mutex);
	memcpy((void *)&EncPara, (void *)Enc_Param, sizeof(EncPara));
	//also ends a job that timed out
	rtn = JPEG_Module_Reset();
	if (rtn) {
		d_printk(DBG_INF_ERR, "JPEG_Module_Reset fail !\n");
		rtn = -1;
		goto exit;
	}
	reinit_completion(&handle->irq_done);
	JPEG_SetIntEnable();
	rtn = JPEG_SetEncParam(&EncPara);
	if (rtn) {
		d_printk(DBG_INF_ERR, "========JPEG_Enc: JPEG_SetEncParam fail !\n");
		rtn = -1;
		goto exit;
	}
	JPEG_SetOutLengthMux(1);
	JPEG_SetEncDecStart();
	val = wait_for_completion_timeout(&handle->irq_done, msecs_to_jiffies(EncPara.timeout));//ms
	if (val == 0) {
		d_printk(DBG_INF_ERR, "========JPEG_Enc: timeout !\n");
		rtn = -1;
		goto exit;
	}
	if (val > 0) {
		d_printk(DBG_INF_DEBUG, "========JPEG_Enc: irq_done !\n");
	}
	//handle->stm_len = JPEG_GetSTMLenStatus(handle);
	handle->stm_len = JPEG_GetOutLength();
	d_printk(DBG_INF_DEBUG, "JPEG_Enc: stm_len 0x%x\n", handle->stm_len);
	*(uint32_t *)JPG_Size = handle->stm_len;
	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Enc);

static uint16_t read_short(uint8_t **in)
{
	uint8_t *ptr = *in;
	*in += 2;
	return (ptr[0] << 8) | ptr[1];
}

void JPEG_Fix_ImgSize(uint32_t imgsize_ptr)
{
	uint8_t *ptr = NULL;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (imgsize_ptr == 0)) {
		d_printk(DBG_INF_ERR, "JPEG_Fix_ImgSize fail : handle %p, imgsize_ptr 0x%x !\n", handle, imgsize_ptr);
		return;
	}

	ptr = (uint8_t *)(imgsize_ptr);
	ptr[0] = (handle->imgsize.height >> 8) & 0xFF;
	ptr[1] = handle->imgsize.height & 0xFF;
	ptr[2] = (handle->imgsize.width >> 8) & 0xFF;
	ptr[3] = handle->imgsize.width & 0xFF;
	__cpuc_flush_dcache_area((void *)ptr, 4);//cache
}

int JPEG_Dec_GetImgInfo(struct DecParam *Dec_Param, struct ImgInfo *img_info)
{
	int rtn = 0;
	uint8_t found = 0;
	uint8_t *jpg = NULL;
	uint8_t *ptr = NULL;
	uint8_t *end = NULL;
	uint16_t tag = 0, len = 0;
	uint16_t width = 0, height = 0;
	struct DecParam DecPara;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (!Dec_Param) || (!img_info)) {
		d_printk(DBG_INF_ERR, "JPEG_Dec_GetImgInfo fail : handle %p, Dec_Param %p, img_info %p !\n",
			handle, Dec_Param, img_info);
		return -1;
	}

	if ((Dec_Param->JPG_Addr == 0) || (Dec_Param->JPG_VirAddr == 0) || (Dec_Param->JPG_Size == 0)) {
		d_printk(DBG_INF_ERR, "JPEG_Dec_GetImgInfo fail : JPG_Addr 0x%x, JPG_VirAddr 0x%x, JPG_Size 0x%x !\n",
			Dec_Param->JPG_Addr, Dec_Param->JPG_VirAddr, Dec_Param->JPG_Size);
		return -1;
	}

	memset((void *)&DecPara, 0x00, sizeof(DecPara));

	mutex_lock(&handle->jpeg_mutex);
	memcpy((void *)&DecPara, (void *)Dec_Param, sizeof(DecPara));
	jpg = (uint8_t *)(DecPara.JPG_VirAddr);
	ptr = jpg;
	end = jpg + DecPara.JPG_Size;//length
	d_printk(DBG_INF_DEBUG, "JPEG_Dec_GetImgInfo: JPG_VirAddr 0x%x, JPG_Size = 0x%x\n",
		DecPara.JPG_VirAddr, DecPara.JPG_Size);
	tag = read_short(&ptr);
	if (tag != JPEG_IMAGE_START) {
		d_printk(DBG_INF_ERR, "JPEG_Dec_GetImgInfo: unsupported image format, not found SOI !\n");
		rtn = -1;
		goto exit;
	}

	while (ptr < (end - 5)) {
		tag = read_short(&ptr);
		len = read_short(&ptr);
		if ((tag == JPEG_FRAME_START) && ((end - ptr) >= 5)) {
			found = 1;
			break;
		}
		if (tag >= JPEG_MODULO_START && tag <= JPEG_MODULO_END) {
			continue;
		}
		if ((tag == JPEG_SCAN_START) || (tag == JPEG_IMAGE_END)) {
			rtn = -1;
			goto exit;
		}
		ptr += len - 2;//skip data segment
	}
	if (!found) {
		d_printk(DBG_INF_ERR, "JPEG_Dec_GetImgInfo: unsupported image format, not found SOF !\n");
		rtn = -1;
		goto exit;
	}

	++ptr;//skip image precision byte
	d_printk(DBG_INF_DEBUG, "JPEG_Dec_GetImgInfo: ptr = %p\n", ptr);
	height = (ptr[0] << 8) | ptr[1];
	width = (ptr[2] << 8) | ptr[3];
	handle->imgsize.height = height;
	handle->imgsize.width = width;
	d_printk(DBG_INF_DEBUG, "JPEG_Dec_GetImgInfo: width = %d, height = %d\n", width, height);

	img_info->PicHeight = read_short(&ptr);
	img_info->PicWidth = read_short(&ptr);
	img_info->ClipHeight = img_info->PicHeight - height;
	img_info->ClipWidth = img_info->PicWidth - width;
	img_info->MaxHeight = JPEG_HEIGHT_MAX;
	img_info->MaxWidth = JPEG_WIDTH_MAX;
	d_printk(DBG_INF_DEBUG, "JPEG_Get_ImgInfo: PicWidth = %d, PicHeight = %d, ClipWidth = %d, ClipHeight = %d, MaxWidth = %d, MaxHeight = %d\n",
		img_info->PicWidth, img_info->PicHeight, img_info->ClipWidth, img_info->ClipHeight, img_info->MaxWidth, img_info->MaxHeight);

	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	d_printk(DBG_INF_ERR, "JPEG_Get_ImgInfo fail !\n");
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Dec_GetImgInfo);

int JPEG_Unalign16_Dec_GetImgInfo(struct DecParam *Dec_Param, struct ImgInfo *img_info)
{
	int rtn = 0;
	uint8_t found = 0;
	uint8_t *jpg = NULL;
	uint8_t *ptr = NULL;
	uint8_t *end = NULL;
	//uint8_t *end_ptr = NULL;
	uint16_t tag = 0, len = 0;
	uint16_t width = 0, height = 0;
	uint16_t offset = 0;
	struct DecParam DecPara;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (!Dec_Param) || (!img_info)) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo fail : handle %p, Dec_Param %p, img_info %p !\n",
			handle, Dec_Param, img_info);
		return -1;
	}

	if ((Dec_Param->JPG_Addr == 0) || (Dec_Param->JPG_VirAddr == 0) || (Dec_Param->JPG_Size == 0)) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo fail : JPG_Addr 0x%x, JPG_VirAddr 0x%x, JPG_Size 0x%x !\n",
			Dec_Param->JPG_Addr, Dec_Param->JPG_VirAddr, Dec_Param->JPG_Size);
		return -1;
	}

	memset((void *)&DecPara, 0x00, sizeof(DecPara));

	mutex_lock(&handle->jpeg_mutex);
	memcpy((void *)&DecPara, (void *)Dec_Param, sizeof(DecPara));
	jpg = (uint8_t *)(DecPara.JPG_VirAddr);
	ptr = jpg;
	end = jpg + DecPara.JPG_Size;//length
	//end_ptr = end - 2;
	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec_GetImgInfo: JPG_VirAddr 0x%x, JPG_Size = 0x%x\n",
		DecPara.JPG_VirAddr, DecPara.JPG_Size);
	tag = read_short(&ptr);
	if (tag != JPEG_IMAGE_START) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo: unsupported image format, not found SOI !\n");
		rtn = -1;
		goto exit;
	}
	/*if (read_short(&end_ptr) != JPEG_IMAGE_END) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo: unsupported image format, not found EOI !\n");
		rtn = -1;
		goto exit;
	}*/

	while (ptr < (end - 5)) {
		tag = read_short(&ptr);
		len = read_short(&ptr);
		if ((tag == JPEG_FRAME_START) && ((end - ptr) >= 5)) {
			found = 1;
			break;
		}
		if (tag >= JPEG_MODULO_START && tag <= JPEG_MODULO_END) {
			continue;
		}
		if ((tag == JPEG_SCAN_START) || (tag == JPEG_IMAGE_END)) {
			rtn = -1;
			goto exit;
		}
		ptr += len - 2;//skip data segment
	}
	if (!found) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo: unsupported image format, not found SOF !\n");
		rtn = -1;
		goto exit;
	}

	++ptr;//skip image precision byte
	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec_GetImgInfo: ptr = %p\n", ptr);
	offset = (uint32_t)ptr - (uint32_t)jpg;
	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec_GetImgInfo: offset = 0x%x\n", offset);
	handle->imgsize_ptr = (uint32_t)ptr;
	height = (ptr[0] << 8) | ptr[1];
	width = (ptr[2] << 8) | ptr[3];
	handle->imgsize.height = height;
	handle->imgsize.width = width;
	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec_GetImgInfo: width = %d, height = %d\n", width, height);

	ptr[0] = (ALIGN_TO(height, 16) >> 8) & 0xFF;
	ptr[1] = ALIGN_TO(height, 16) & 0xFF;
	ptr[2] = (ALIGN_TO(width, 16) >> 8) & 0xFF;
	ptr[3] = ALIGN_TO(width, 16) & 0xFF;
	__cpuc_flush_dcache_area((void *)ptr, 4);//cache

	img_info->PicHeight = read_short(&ptr);
	img_info->PicWidth = read_short(&ptr);
	img_info->ClipHeight = img_info->PicHeight - height;
	img_info->ClipWidth = img_info->PicWidth - width;
	img_info->MaxHeight = JPEG_HEIGHT_MAX;
	img_info->MaxWidth = JPEG_WIDTH_MAX;
	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec_GetImgInfo: PicWidth = %d, PicHeight = %d, ClipWidth = %d, ClipHeight = %d, MaxWidth = %d, MaxHeight = %d\n",
		img_info->PicWidth, img_info->PicHeight, img_info->ClipWidth, img_info->ClipHeight, img_info->MaxWidth, img_info->MaxHeight);

	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec_GetImgInfo fail !\n");
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Unalign16_Dec_GetImgInfo);

int JPEG_Dec(struct DecParam *Dec_Param)
{
	int rtn = 0;
	uint32_t val = 0;
	struct DecParam DecPara;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (!Dec_Param)) {
		d_printk(DBG_INF_ERR, "JPEG_Dec fail : handle %p, Dec_Param %p !\n", handle, Dec_Param);
		return -1;
	}

	d_printk(DBG_INF_DEBUG, "JPEG_Dec\n");
	memset((void *)&DecPara, 0x00, sizeof(DecPara));

	mutex_lock(&handle->jpeg_mutex);
	memcpy((void *)&DecPara, (void *)Dec_Param, sizeof(DecPara));
	msleep(1);
	rtn = JPEG_Module_Reset();
	if (rtn) {
		d_printk(DBG_INF_ERR, "JPEG_Module_Reset fail !\n");
		rtn = -1;
		goto exit;
	}
	msleep(1);
	reinit_completion(&handle->irq_done);
	JPEG_SetIntEnable();
	rtn = JPEG_SetDecParam(&DecPara);
	if (rtn) {
		d_printk(DBG_INF_ERR, "========JPEG_Dec: JPEG_SetDecParam fail !\n");
		rtn = -1;
		goto exit;
	}
	JPEG_SetEncDecStart();
	val = wait_for_completion_timeout(&handle->irq_done, msecs_to_jiffies(DecPara.timeout));//ms
	if (val == 0) {
		d_printk(DBG_INF_ERR, "========JPEG_Dec: timeout !\n");
		rtn = -1;
		goto exit;
	}
	if (val > 0) {
		d_printk(DBG_INF_DEBUG, "========JPEG_Dec: irq_done !\n");
	}
	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Dec);

int JPEG_Unalign16_Dec(struct DecParam *Dec_Param)
{
	int rtn = 0;
	uint32_t val = 0;
	struct DecParam DecPara;
	jpeg_context_t *handle = JPEG_Get_Context();

	if ((!handle) || (!Dec_Param)) {
		d_printk(DBG_INF_ERR, "JPEG_Unalign16_Dec fail : handle %p, Dec_Param %p !\n", handle, Dec_Param);
		return -1;
	}

	d_printk(DBG_INF_DEBUG, "JPEG_Unalign16_Dec\n");
	memset((void *)&DecPara, 0x00, sizeof(DecPara));

	mutex_lock(&handle->jpeg_mutex);
	memcpy((void *)&DecPara, (void *)Dec_Param, sizeof(DecPara));
	rtn = JPEG_Module_Reset();
	if (rtn) {
		d_printk(DBG_INF_ERR, "JPEG_Module_Reset fail !\n");
		rtn = -1;
		goto exit;
	}
	reinit_completion(&handle->irq_done);
	JPEG_SetIntEnable();
	rtn = JPEG_SetDecParam(&DecPara);
	if (rtn) {
		d_printk(DBG_INF_ERR, "========JPEG_Unalign16_Dec: JPEG_SetDecParam fail !\n");
		rtn = -1;
		goto exit;
	}
	JPEG_SetEncDecStart();
	val = wait_for_completion_timeout(&handle->irq_done, msecs_to_jiffies(DecPara.timeout));//ms
	if (val == 0) {
		JPEG_Fix_ImgSize(handle->imgsize_ptr);
		d_printk(DBG_INF_ERR, "========JPEG_Unalign16_Dec: timeout !\n");
		rtn = -1;
		goto exit;
	}
	if (val > 0) {
		d_printk(DBG_INF_DEBUG, "========JPEG_Unalign16_Dec: irq_done !\n");
	}
	JPEG_Fix_ImgSize(handle->imgsize_ptr);
	mutex_unlock(&handle->jpeg_mutex);

	return rtn;

exit:
	mutex_unlock(&handle->jpeg_mutex);
	return rtn;
}
EXPORT_SYMBOL(JPEG_Unalign16_Dec);

int JPEG_Deinit(void)
{
	int rtn = 0;
	jpeg_context_t *handle = JPEG_Get_Context();

	if (!handle) {
		printk("JPEG_Deinit fail : handle %p !\n", handle);
		return -1;
	}

	printk("JPEG_Deinit: init_cnt %d\n", handle->init_cnt);
	mutex_lock(&handle->jpeg_mutex);
	handle->init_cnt--;
	if (handle->init_cnt == 0) {
		JPEG_Clk_Down();
	}
	mutex_unlock(&handle->jpeg_mutex);

	return rtn;
}
EXPORT_SYMBOL(JPEG_Deinit);

