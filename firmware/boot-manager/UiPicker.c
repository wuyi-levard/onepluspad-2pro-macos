/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Dark minimalist icon-based boot picker theme ("picker") for UniXNU on
 * EFI_GRAPHICS_OUTPUT_PROTOCOL (3392x2400 native landscape, with automatic
 * fallback to the built-in default renderer on small/portrait panels, Tools
 * submenus, or >4 OS entries).
 *
 * Pure integer fixed-point rendering (no floating point in UEFI), on-demand
 * dirty-rectangle Blt (no persistent multi-card caches), and built-in
 * copyright-safe geometric icons + OFL-1.1 bilingual EN/ZH bitmap fonts.
 */

#include "Internal.h"
#include "PickerIcons.h"
#include "PickerFont.h"
#include "PickerI18n.h"

#define PIXEL(r, g, b)  { (b), (g), (r), 0 }

STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBg             = PIXEL (0x0A, 0x0B, 0x0E);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCardIdle       = PIXEL (0x14, 0x16, 0x1B);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCardSel        = PIXEL (0x20, 0x23, 0x2B);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBorderIdle     = PIXEL (0x26, 0x29, 0x31);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mBorderSel      = PIXEL (0xE8, 0xEC, 0xF4);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mWellIdle       = PIXEL (0x1B, 0x1E, 0x25);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mWellSel        = PIXEL (0x2A, 0x2E, 0x38);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mFgBright       = PIXEL (0xF2, 0xF4, 0xF8);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mFgMuted        = PIXEL (0x8E, 0x94, 0xA0);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mFgDim          = PIXEL (0x5C, 0x62, 0x6E);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mIconAccSel     = PIXEL (0xB4, 0xBC, 0xCC);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mIconAccIdle    = PIXEL (0x56, 0x5C, 0x6A);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mPillIdle       = PIXEL (0x16, 0x18, 0x1E);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mPillSel        = PIXEL (0xEC, 0xEF, 0xF5);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mRule           = PIXEL (0x22, 0x25, 0x2C);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mAmber          = PIXEL (0xF5, 0xB9, 0x71);
STATIC CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mError          = PIXEL (0xF8, 0x71, 0x71);

#define PICKER_MIN_WIDTH   1600U
/* Minimum height that satisfies ComputeLayout's vertical budget (Status + Notice + Card + Pill + Footer >= 1699px). */
#define PICKER_MIN_HEIGHT  1720U
#define PICKER_MAX_OS      4U
#define PICKER_MAX_UTILS   6U

#define PICKER_CARD_W      560U
#define PICKER_CARD_H      640U
#define PICKER_CARD_IND_H  72U
#define PICKER_CARD_RADIUS 56U
#define PICKER_WELL_SIZE   320U
#define PICKER_WELL_RADIUS 64U
#define PICKER_PILL_H      112U
#define PICKER_PILL_PAD_X  48U
#define PICKER_PILL_GAP    52U

typedef struct {
  BOOLEAN  Valid;
  UINTN    OsCount;
  UINTN    OsIndices[PICKER_MAX_OS];
  UINTN    UtilCount;
  UINTN    UtilIndices[PICKER_MAX_UTILS]; /* Index == Config->EntryCount denotes virtual Lang pill */
  UINTN    CardGap;
  UINTN    CardStartX;
  UINTN    CardY;
  UINTN    StatusY;
  UINTN    NoticeY;
  UINTN    PillY;
  UINTN    PillX[PICKER_MAX_UTILS];
  UINTN    PillW[PICKER_MAX_UTILS];
  UINTN    RuleY;
  UINTN    HintY;
} PICKER_LAYOUT;

/* ---------------------------------------------------------------------------
 * Pixel & integer geometry primitives (all drawing into caller-owned buffers)
 * --------------------------------------------------------------------------- */

STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL
BlendPixel (
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Dst,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Src,
  IN UINT32                         Alpha,
  IN UINT32                         MaxAlpha
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Out;
  UINT32                         Inv;

  if (Alpha == 0) {
    return Dst;
  }
  if (Alpha >= MaxAlpha) {
    return Src;
  }

  Inv          = MaxAlpha - Alpha;
  Out.Red      = (UINT8)((Dst.Red * Inv + Src.Red * Alpha + (MaxAlpha / 2U)) / MaxAlpha);
  Out.Green    = (UINT8)((Dst.Green * Inv + Src.Green * Alpha + (MaxAlpha / 2U)) / MaxAlpha);
  Out.Blue     = (UINT8)((Dst.Blue * Inv + Src.Blue * Alpha + (MaxAlpha / 2U)) / MaxAlpha);
  Out.Reserved = 0;
  return Out;
}

STATIC VOID
BufFill (
  OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN  UINTN                          Count,
  IN  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINTN  i;

  for (i = 0; i < Count; ++i) {
    Buf[i] = Color;
  }
}

/*
 * Compute 0..16 anti-aliased coverage of pixel (Px, Py) inside a rounded rect
 * [Rx, Rx+Rw) x [Ry, Ry+Rh) with corner radius R using 4x4 subpixel sampling
 * in the four corner squares only.
 */
STATIC UINT32
RoundRectCoverage (
  IN INTN  Px,
  IN INTN  Py,
  IN INTN  Rx,
  IN INTN  Ry,
  IN INTN  Rw,
  IN INTN  Rh,
  IN INTN  R
  )
{
  INTN    Lx;
  INTN    Ly;
  INTN    Cx;
  INTN    Cy;
  INTN    R4;
  INTN    R4Sq;
  INTN    Sx;
  INTN    Sy;
  UINT32  Hits;

  if ((Px < Rx) || (Px >= Rx + Rw) || (Py < Ry) || (Py >= Ry + Rh)) {
    return 0;
  }
  if (R <= 0) {
    return 16;
  }

  Lx = Px - Rx;
  Ly = Py - Ry;

  if ((Lx >= R) && (Lx < Rw - R)) {
    return 16;
  }
  if ((Ly >= R) && (Ly < Rh - R)) {
    return 16;
  }

  Cx   = (Lx < R) ? (R * 8) : ((Rw - R) * 8);
  Cy   = (Ly < R) ? (R * 8) : ((Rh - R) * 8);
  R4   = R * 8;
  R4Sq = R4 * R4;
  Hits = 0;

  for (Sy = 0; Sy < 4; ++Sy) {
    INTN  Dy = (Ly * 8 + Sy * 2 + 1) - Cy;
    for (Sx = 0; Sx < 4; ++Sx) {
      INTN  Dx = (Lx * 8 + Sx * 2 + 1) - Cx;
      if (Dx * Dx + Dy * Dy <= R4Sq) {
        Hits++;
      }
    }
  }

  return Hits;
}

STATIC VOID
BufDrawRoundRect (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           Rx,
  IN     INTN                           Ry,
  IN     INTN                           Rw,
  IN     INTN                           Rh,
  IN     INTN                           Radius,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Border,
  IN     INTN                           BorderW
  )
{
  INTN    X0;
  INTN    Y0;
  INTN    X1;
  INTN    Y1;
  INTN    Py;
  INTN    Px;
  INTN    InR;
  UINT32  Outer;
  UINT32  Inner;

  if ((Rw <= 0) || (Rh <= 0)) {
    return;
  }
  if (Radius * 2 > Rw) {
    Radius = Rw / 2;
  }
  if (Radius * 2 > Rh) {
    Radius = Rh / 2;
  }

  X0  = MAX ((INTN)0, Rx);
  Y0  = MAX ((INTN)0, Ry);
  X1  = MIN ((INTN)BufW, Rx + Rw);
  Y1  = MIN ((INTN)BufH, Ry + Rh);
  InR = (Radius > BorderW) ? (Radius - BorderW) : 0;

  for (Py = Y0; Py < Y1; ++Py) {
    for (Px = X0; Px < X1; ++Px) {
      Outer = RoundRectCoverage (Px, Py, Rx, Ry, Rw, Rh, Radius);
      if (Outer == 0) {
        continue;
      }
      if (BorderW > 0) {
        Inner = RoundRectCoverage (
                  Px,
                  Py,
                  Rx + BorderW,
                  Ry + BorderW,
                  Rw - 2 * BorderW,
                  Rh - 2 * BorderW,
                  InR
                  );
        if (Inner == 16) {
          Buf[(UINTN)Py * BufW + (UINTN)Px] = Fill;
        } else if (Inner == 0) {
          Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendPixel (Buf[(UINTN)Py * BufW + (UINTN)Px], Border, Outer, 16);
        } else {
          EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Mixed = BlendPixel (Border, Fill, Inner, 16);
          Buf[(UINTN)Py * BufW + (UINTN)Px]    = BlendPixel (Buf[(UINTN)Py * BufW + (UINTN)Px], Mixed, Outer, 16);
        }
      } else {
        Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendPixel (Buf[(UINTN)Py * BufW + (UINTN)Px], Fill, Outer, 16);
      }
    }
  }
}

/* ---------------------------------------------------------------------------
 * RLE decoders for icons and 4-bit nibble-packed fonts
 * --------------------------------------------------------------------------- */

STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL
BlendTwoLayer (
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Dst,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Acc,
  IN UINT32                         Aa,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fg,
  IN UINT32                         Fa
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Out;
  UINT32                         Sum;
  UINT32                         Rem;

  /* Generator clamps Fa + Aa <= 15 (disjoint coverage layers). */
  Sum = Fa + Aa;
  if (Sum > 15U) {
    Aa  = (Fa <= 15U) ? (15U - Fa) : 0U;
    Sum = Fa + Aa;
  }
  Rem          = 15U - Sum;
  Out.Blue     = (UINT8)(((UINT32)Dst.Blue  * Rem + (UINT32)Acc.Blue  * Aa + (UINT32)Fg.Blue  * Fa + 7U) / 15U);
  Out.Green    = (UINT8)(((UINT32)Dst.Green * Rem + (UINT32)Acc.Green * Aa + (UINT32)Fg.Green * Fa + 7U) / 15U);
  Out.Red      = (UINT8)(((UINT32)Dst.Red   * Rem + (UINT32)Acc.Red   * Aa + (UINT32)Fg.Red   * Fa + 7U) / 15U);
  Out.Reserved = 0;
  return Out;
}

STATIC VOID
BufDrawIcon (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           DstX,
  IN     INTN                           DstY,
  IN     CONST PICKER_ICON              *Icon,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fg,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Acc
  )
{
  UINTN   Total;
  UINTN   Pos;
  UINTN   Idx;
  UINT32  W;

  if ((Icon == NULL) || (Icon->Data == NULL) || (Icon->Width == 0) || (Icon->Height == 0)) {
    return;
  }

  W     = Icon->Width;
  Total = (UINTN)Icon->Width * (UINTN)Icon->Height;
  Pos   = 0;
  Idx   = 0;

  while ((Idx < Icon->DataLen) && (Pos < Total)) {
    UINT8  Tag = Icon->Data[Idx++];
    if (Tag < 0x80U) {
      UINTN  Cnt = (UINTN)Tag + 1U;
      UINTN  k;
      for (k = 0; (k < Cnt) && (Idx < Icon->DataLen) && (Pos < Total); ++k, ++Pos) {
        UINT8  Val = Icon->Data[Idx++];
        if (Val != 0) {
          INTN  Px = DstX + (INTN)(Pos % W);
          INTN  Py = DstY + (INTN)(Pos / W);
          if ((Px >= 0) && (Px < (INTN)BufW) && (Py >= 0) && (Py < (INTN)BufH)) {
            UINT32  Fa = (UINT32)(Val >> 4);
            UINT32  Aa = (UINT32)(Val & 0x0FU);
            Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendTwoLayer (
              Buf[(UINTN)Py * BufW + (UINTN)Px],
              Acc,
              Aa,
              Fg,
              Fa
              );
          }
        }
      }
    } else {
      if (Idx >= Icon->DataLen) {
        break;
      }
      UINTN  Cnt = (UINTN)(Tag - 0x80U) + 2U;
      UINT8  Val = Icon->Data[Idx++];
      if (Val == 0) {
        Pos += Cnt;
      } else {
        UINT32  Fa = (UINT32)(Val >> 4);
        UINT32  Aa = (UINT32)(Val & 0x0FU);
        UINTN   k;
        for (k = 0; (k < Cnt) && (Pos < Total); ++k, ++Pos) {
          INTN  Px = DstX + (INTN)(Pos % W);
          INTN  Py = DstY + (INTN)(Pos / W);
          if ((Px >= 0) && (Px < (INTN)BufW) && (Py >= 0) && (Py < (INTN)BufH)) {
            Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendTwoLayer (
              Buf[(UINTN)Py * BufW + (UINTN)Px],
              Acc,
              Aa,
              Fg,
              Fa
              );
          }
        }
      }
    }
  }
}

STATIC CONST PICKER_GLYPH *
FindGlyph (
  IN CONST PICKER_FONT  *Font,
  IN CHAR16             Cp
  )
{
  UINTN  Lo;
  UINTN  Hi;

  if ((Font == NULL) || (Font->GlyphCount == 0)) {
    return NULL;
  }

  Lo = 0;
  Hi = Font->GlyphCount;
  while (Lo < Hi) {
    UINTN   Mid = Lo + (Hi - Lo) / 2U;
    UINT16  Cur = Font->Glyphs[Mid].Codepoint;
    if (Cur == (UINT16)Cp) {
      return &Font->Glyphs[Mid];
    }
    if (Cur < (UINT16)Cp) {
      Lo = Mid + 1U;
    } else {
      Hi = Mid;
    }
  }

  if (Cp != L'?') {
    return FindGlyph (Font, L'?');
  }
  return NULL;
}

STATIC UINTN
MeasureText (
  IN CONST PICKER_FONT  *Font,
  IN CONST CHAR16       *Text
  )
{
  UINTN  Width;
  UINTN  i;

  if ((Font == NULL) || (Text == NULL)) {
    return 0;
  }

  Width = 0;
  for (i = 0; Text[i] != L'\0'; ++i) {
    CONST PICKER_GLYPH  *G = FindGlyph (Font, Text[i]);
    if (G != NULL) {
      Width += G->Advance;
    }
  }
  return Width;
}

STATIC VOID
FitTextEllipsis (
  IN  CONST PICKER_FONT  *Font,
  IN  CONST CHAR16       *Text,
  IN  UINTN              MaxWidth,
  OUT CHAR16             *Out,
  IN  UINTN              OutCap
  )
{
  UINTN  Len;
  UINTN  EllW;
  UINTN  Used;
  UINTN  i;

  if ((Out == NULL) || (OutCap == 0)) {
    return;
  }
  Out[0] = L'\0';
  if ((Text == NULL) || (MaxWidth == 0)) {
    return;
  }

  Len = StrLen (Text);
  if ((Len < OutCap) && (MeasureText (Font, Text) <= MaxWidth)) {
    CopyMem (Out, Text, (Len + 1U) * sizeof (CHAR16));
    return;
  }

  EllW = MeasureText (Font, L"...");
  if ((MaxWidth <= EllW) || (OutCap <= 4U)) {
    Used = 0;
    for (i = 0; (i < Len) && (i + 1U < OutCap); ++i) {
      CONST PICKER_GLYPH  *G = FindGlyph (Font, Text[i]);
      UINTN               Aw = (G != NULL) ? G->Advance : 0U;
      if (Used + Aw > MaxWidth) {
        break;
      }
      Out[i] = Text[i];
      Used  += Aw;
    }
    Out[i] = L'\0';
    return;
  }

  Used = 0;
  for (i = 0; (i < Len) && (i + 4U < OutCap); ++i) {
    CONST PICKER_GLYPH  *G = FindGlyph (Font, Text[i]);
    UINTN               Aw = (G != NULL) ? G->Advance : 0U;
    if (Used + Aw + EllW > MaxWidth) {
      break;
    }
    Out[i] = Text[i];
    Used  += Aw;
  }
  Out[i++] = L'.';
  Out[i++] = L'.';
  Out[i++] = L'.';
  Out[i]   = L'\0';
}

STATIC VOID
BlendNibblePair (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           Gx,
  IN     INTN                           Gy,
  IN     UINTN                          Gw,
  IN     UINTN                          TotalPx,
  IN     UINTN                          PxIndex,
  IN     UINT8                          ByteVal,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINT32  A0 = (UINT32)(ByteVal >> 4);
  UINT32  A1 = (UINT32)(ByteVal & 0x0FU);

  if ((A0 != 0) && (PxIndex < TotalPx)) {
    INTN  Px = Gx + (INTN)(PxIndex % Gw);
    INTN  Py = Gy + (INTN)(PxIndex / Gw);
    if ((Px >= 0) && (Px < (INTN)BufW) && (Py >= 0) && (Py < (INTN)BufH)) {
      Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendPixel (Buf[(UINTN)Py * BufW + (UINTN)Px], Color, A0, 15U);
    }
  }
  if ((A1 != 0) && (PxIndex + 1U < TotalPx)) {
    INTN  Px = Gx + (INTN)((PxIndex + 1U) % Gw);
    INTN  Py = Gy + (INTN)((PxIndex + 1U) / Gw);
    if ((Px >= 0) && (Px < (INTN)BufW) && (Py >= 0) && (Py < (INTN)BufH)) {
      Buf[(UINTN)Py * BufW + (UINTN)Px] = BlendPixel (Buf[(UINTN)Py * BufW + (UINTN)Px], Color, A1, 15U);
    }
  }
}

STATIC VOID
BufDrawGlyph (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           PenX,
  IN     INTN                           TopY,
  IN     CONST PICKER_FONT              *Font,
  IN     CONST PICKER_GLYPH             *G,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINTN        TotalPx;
  UINTN        PackedBytes;
  UINTN        OutByte;
  UINTN        Idx;
  CONST UINT8  *Src;
  INTN         Gx;
  INTN         Gy;

  if ((G == NULL) || (G->Width == 0) || (G->Height == 0) || (G->DataLen == 0)) {
    return;
  }
  if ((UINT64)G->DataOffset + (UINT64)G->DataLen > (UINT64)Font->DataSize) {
    return;
  }

  TotalPx     = (UINTN)G->Width * (UINTN)G->Height;
  PackedBytes = (TotalPx + 1U) / 2U;
  Src         = Font->Data + G->DataOffset;
  Gx          = PenX + (INTN)G->OffsetX;
  Gy          = TopY + (INTN)G->OffsetY;
  OutByte     = 0;
  Idx         = 0;

  while ((Idx < G->DataLen) && (OutByte < PackedBytes)) {
    UINT8  Tag = Src[Idx++];
    if (Tag < 0x80U) {
      UINTN  Cnt = (UINTN)Tag + 1U;
      UINTN  k;
      for (k = 0; (k < Cnt) && (Idx < G->DataLen) && (OutByte < PackedBytes); ++k, ++OutByte) {
        UINT8  Val = Src[Idx++];
        if (Val != 0) {
          BlendNibblePair (Buf, BufW, BufH, Gx, Gy, G->Width, TotalPx, OutByte * 2U, Val, Color);
        }
      }
    } else {
      if (Idx >= G->DataLen) {
        break;
      }
      UINTN  Cnt = (UINTN)(Tag - 0x80U) + 2U;
      UINT8  Val = Src[Idx++];
      if (Val == 0) {
        OutByte += Cnt;
      } else {
        UINTN  k;
        for (k = 0; (k < Cnt) && (OutByte < PackedBytes); ++k, ++OutByte) {
          BlendNibblePair (Buf, BufW, BufH, Gx, Gy, G->Width, TotalPx, OutByte * 2U, Val, Color);
        }
      }
    }
  }
}

STATIC UINTN
BufDrawText (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf,
  IN     UINTN                          BufW,
  IN     UINTN                          BufH,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CONST PICKER_FONT              *Font,
  IN     CONST CHAR16                   *Text,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN   PenX;
  UINTN  i;

  if ((Font == NULL) || (Text == NULL)) {
    return 0;
  }

  PenX = X;
  for (i = 0; Text[i] != L'\0'; ++i) {
    CONST PICKER_GLYPH  *G = FindGlyph (Font, Text[i]);
    if (G != NULL) {
      BufDrawGlyph (Buf, BufW, BufH, PenX, Y, Font, G, Color);
      PenX += (INTN)G->Advance;
    }
  }
  return (PenX > X) ? (UINTN)(PenX - X) : 0U;
}

STATIC VOID
GopFillRect (
  IN UNIXNU_UI                      *Ui,
  IN UINTN                          X,
  IN UINTN                          Y,
  IN UINTN                          W,
  IN UINTN                          H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  if ((Ui->Gop == NULL) || (X >= Ui->Width) || (Y >= Ui->Height) || (W == 0) || (H == 0)) {
    return;
  }
  W = MIN (W, Ui->Width - X);
  H = MIN (H, Ui->Height - Y);
  Ui->Gop->Blt (Ui->Gop, &Color, EfiBltVideoFill, 0, 0, X, Y, W, H, 0);
}

STATIC VOID
BlitTextBand (
  IN UNIXNU_UI                      *Ui,
  IN UINTN                          BandY,
  IN UINTN                          BandH,
  IN CONST PICKER_FONT              *Font,
  IN CONST CHAR16                   *Text,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  CHAR16                         Fit[160];
  UINTN                          MaxW;
  UINTN                          Tw;
  UINTN                          BufW;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  INTN                           Ty;

  if ((Ui->Gop == NULL) || (BandY + BandH > Ui->Height)) {
    return;
  }

  MaxW = (Ui->Width > 280U) ? (Ui->Width - 280U) : Ui->Width;
  FitTextEllipsis (Font, Text, MaxW, Fit, ARRAY_SIZE (Fit));
  Tw   = MeasureText (Font, Fit);
  BufW = Ui->Width;
  Buf  = AllocatePool (BufW * BandH * sizeof (*Buf));
  if (Buf == NULL) {
    GopFillRect (Ui, 0, BandY, Ui->Width, BandH, mBg);
    return;
  }

  BufFill (Buf, BufW * BandH, mBg);
  if (Tw > 0) {
    Ty = (BandH > Font->LineHeight) ? (INTN)((BandH - Font->LineHeight) / 2U) : 0;
    BufDrawText (Buf, BufW, BandH, (INTN)((BufW - Tw) / 2U), Ty, Font, Fit, Color);
  }
  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, 0, BandY, BufW, BandH, 0);
  FreePool (Buf);
}

/* ---------------------------------------------------------------------------
 * Entry classification, icons, labels, and layout calculation
 * --------------------------------------------------------------------------- */

STATIC BOOLEAN
EntryIsUtility (
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  if (Entry->Type != UniXNUEntryAction) {
    return FALSE;
  }
  switch (Entry->Action) {
    case UniXNUActionReset:
    case UniXNUActionShutdown:
    case UniXNUActionFastboot:
      return TRUE;
    default:
      return FALSE;
  }
}

STATIC VOID
PickerVerticalAnchors (
  IN  UINTN  Height,
  OUT UINTN  *StatusY,
  OUT UINTN  *NoticeY,
  OUT UINTN  *HintY
  )
{
  *StatusY = (Height * 16U) / 100U;
  *NoticeY = *StatusY + gPickerFontLarge.LineHeight + 24U;
  *HintY   = Height - 216U;
}

STATIC PICKER_OS_ICON_ID
OsIconForEntry (
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  if (Entry->Id != NULL) {
    if (AsciiStrCmp (Entry->Id, "macos") == 0) {
      return PickerIconMacos;
    }
    if (AsciiStrCmp (Entry->Id, "linux") == 0) {
      return PickerIconLinux;
    }
    if (AsciiStrCmp (Entry->Id, "android") == 0) {
      return PickerIconAndroid;
    }
  }
  if (Entry->Type == UniXNUEntryXnu) {
    return PickerIconMacos;
  }
  if (Entry->Type == UniXNUEntryLinux) {
    return PickerIconLinux;
  }
  if ((Entry->Type == UniXNUEntryAction) && (Entry->Action == UniXNUActionAndroid)) {
    return PickerIconAndroid;
  }
  return PickerIconGeneric;
}

STATIC PICKER_UTIL_ICON_ID
UtilIconForEntry (
  IN CONST UNIXNU_ENTRY  *Entry
  )
{
  switch (Entry->Action) {
    case UniXNUActionReset:
      return PickerUtilRestart;
    case UniXNUActionShutdown:
      return PickerUtilPower;
    case UniXNUActionFastboot:
      return PickerUtilFastboot;
    default:
      return PickerUtilRestart;
  }
}

STATIC CONST CHAR16 *
UtilLabelForEntry (
  IN CONST UNIXNU_ENTRY  *Entry,
  IN PICKER_LANG         Lang
  )
{
  switch (Entry->Action) {
    case UniXNUActionReset:
      return PickerStr (Lang, PICKER_STR_ACT_RESTART);
    case UniXNUActionShutdown:
      return PickerStr (Lang, PICKER_STR_ACT_SHUTDOWN);
    case UniXNUActionFastboot:
      return PickerStr (Lang, PICKER_STR_ACT_FASTBOOT);
    default:
      return (Entry->Title != NULL) ? Entry->Title : L"";
  }
}

STATIC VOID
ComputeLayout (
  IN  UNIXNU_UI      *Ui,
  IN  UNIXNU_CONFIG  *Config,
  OUT PICKER_LAYOUT  *L
  )
{
  UINTN        i;
  UINTN        TotalW;
  UINTN        Ux;
  PICKER_LANG  Lang;

  ZeroMem (L, sizeof (*L));
  if ((Ui->Width < PICKER_MIN_WIDTH) || (Ui->Height < PICKER_MIN_HEIGHT) || Ui->Portrait) {
    return;
  }
  if (Ui->PickerInTools) {
    return;
  }

  for (i = 0; i < Config->EntryCount; ++i) {
    if ((Config->Entries[i].Type == UniXNUEntryAction) &&
        ((Config->Entries[i].Action == UniXNUActionTools) ||
         (Config->Entries[i].Action == UniXNUActionExit)))
    {
      return;
    }
    if (EntryIsUtility (&Config->Entries[i])) {
      if (L->UtilCount >= PICKER_MAX_UTILS - 1U) {
        return;
      }
      L->UtilIndices[L->UtilCount++] = i;
    } else {
      if (L->OsCount >= PICKER_MAX_OS) {
        return;
      }
      L->OsIndices[L->OsCount++] = i;
    }
  }

  if (L->OsCount == 0) {
    return;
  }

  /* Append virtual language toggle pill at the end of the utility row. */
  if (Ui->PickerHasLang && (L->UtilCount < PICKER_MAX_UTILS)) {
    L->UtilIndices[L->UtilCount++] = Config->EntryCount;
  }

  /* Card horizontal placement */
  L->CardGap = 128U;
  TotalW     = L->OsCount * PICKER_CARD_W + (L->OsCount - 1U) * L->CardGap;
  if ((TotalW + 160U > Ui->Width) && (L->OsCount > 1U)) {
    UINTN  Avail = (Ui->Width > L->OsCount * PICKER_CARD_W + 120U) ? (Ui->Width - L->OsCount * PICKER_CARD_W - 120U) : 0U;
    L->CardGap   = Avail / (L->OsCount - 1U);
    TotalW       = L->OsCount * PICKER_CARD_W + (L->OsCount - 1U) * L->CardGap;
  }
  if (TotalW > Ui->Width) {
    return;
  }

  L->CardStartX = (Ui->Width - TotalW) / 2U;

  /* Vertical rhythm anchored proportionally to Height (2400 -> matches native 3392x2400 panel) */
  PickerVerticalAnchors (Ui->Height, &L->StatusY, &L->NoticeY, &L->HintY);
  L->CardY   = (Ui->Height * 28U) / 100U;
  if (L->CardY < L->NoticeY + gPickerFontSmall.LineHeight + 44U) {
    L->CardY = L->NoticeY + gPickerFontSmall.LineHeight + 44U;
  }
  L->PillY = L->CardY + PICKER_CARD_H + 148U;
  L->RuleY = Ui->Height - 276U;

  if (L->PillY + PICKER_PILL_H + 36U > L->RuleY) {
    return;
  }

  /*
   * Measure utility pill widths for BOTH EN and ZH up front when the language
   * toggle is enabled, so toggling language mid-loop can never overflow the
   * row width or strand the virtual language focus slot.
   */
  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;
  {
    UINTN  CheckLangs = Ui->PickerHasLang ? 2U : 1U;
    UINTN  Pass;
    for (Pass = 0; Pass < CheckLangs; ++Pass) {
      PICKER_LANG  TestLang = Ui->PickerHasLang ? ((Pass == 0U) ? PickerLangEn : PickerLangZh) : Lang;
      UINTN        TestW    = 0;
      for (i = 0; i < L->UtilCount; ++i) {
        UINTN         EIdx  = L->UtilIndices[i];
        CONST CHAR16  *Text = (EIdx == Config->EntryCount)
                              ? PickerStr (TestLang, PICKER_STR_ACT_LANG_SWITCH)
                              : UtilLabelForEntry (&Config->Entries[EIdx], TestLang);
        UINTN         W     = PICKER_PILL_PAD_X + PICKER_UTIL_ICON_SIZE + 22U + MeasureText (&gPickerFontSmall, Text) + PICKER_PILL_PAD_X;
        if (TestLang == Lang) {
          L->PillW[i] = W;
        }
        TestW += W;
      }
      if (L->UtilCount > 1U) {
        TestW += (L->UtilCount - 1U) * PICKER_PILL_GAP;
      }
      if (TestW + 120U > Ui->Width) {
        return;
      }
      if (TestLang == Lang) {
        TotalW = TestW;
      }
    }
  }

  Ux = (Ui->Width - TotalW) / 2U;
  for (i = 0; i < L->UtilCount; ++i) {
    L->PillX[i] = Ux;
    Ux         += L->PillW[i] + PICKER_PILL_GAP;
  }

  L->Valid = TRUE;
}

/* ---------------------------------------------------------------------------
 * Dirty-rect element renderers
 * --------------------------------------------------------------------------- */

STATIC VOID
DrawTopBar (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config
  )
{
  UINTN                          BandH;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  CHAR16                         Ver[48];
  UINTN                          Vw;

  BandH = gPickerFontSmall.LineHeight + 24U;
  if (100U + BandH > Ui->Height) {
    return;
  }
  Buf = AllocatePool (Ui->Width * BandH * sizeof (*Buf));
  if (Buf == NULL) {
    return;
  }

  BufFill (Buf, Ui->Width * BandH, mBg);
  UnicodeSPrint (Ver, sizeof (Ver), L"UniXNU %a", UNIXNU_VERSION_STRING);
  Vw = MeasureText (&gPickerFontSmall, Ver);
  if (Ui->Width > Vw + 336U) {
    CHAR16  TitleFit[96];
    FitTextEllipsis (&gPickerFontSmall, Config->Title, Ui->Width - 336U - Vw, TitleFit, ARRAY_SIZE (TitleFit));
    BufDrawText (Buf, Ui->Width, BandH, 144, 8, &gPickerFontSmall, TitleFit, mFgMuted);
  }
  if (Ui->Width > Vw + 144U) {
    BufDrawText (Buf, Ui->Width, BandH, (INTN)(Ui->Width - 144U - Vw), 8, &gPickerFontSmall, Ver, mFgDim);
  }
  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, 0, 100U, Ui->Width, BandH, 0);
  FreePool (Buf);
}

STATIC VOID
DrawNoticeSubBanner (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN PICKER_LAYOUT  *L
  )
{
  CHAR16                         Line[192];
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color;
  PICKER_LANG                    Lang;
  UINTN                          i;

  Lang    = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;
  Line[0] = L'\0';
  Color   = mAmber;

  if (Config->Error[0] != '\0') {
    Color = mError;
    UnicodeSPrint (Line, sizeof (Line), L"%s%a", PickerStr (Lang, PICKER_STR_NOTICE_CONFIG_ERR), Config->Error);
  } else if (Ui->Notice[0] != L'\0') {
    Color = mError;
    StrnCpyS (Line, ARRAY_SIZE (Line), Ui->Notice, ARRAY_SIZE (Line) - 1U);
  } else if (Config->Notice[0] != '\0') {
    Color = mAmber;
    if (Lang == PickerLangZh) {
      for (i = 0; i < ARRAY_SIZE (gPickerNoticeMap); ++i) {
        if (AsciiStrCmp (Config->Notice, gPickerNoticeMap[i].English) == 0) {
          StrnCpyS (Line, ARRAY_SIZE (Line), gPickerNoticeMap[i].Chinese, ARRAY_SIZE (Line) - 1U);
          break;
        }
      }
    }
    if (Line[0] == L'\0') {
      UnicodeSPrint (Line, sizeof (Line), L"%a", Config->Notice);
    }
  }

  BlitTextBand (Ui, L->NoticeY, gPickerFontSmall.LineHeight + 16U, &gPickerFontSmall, Line, Color);
}

STATIC VOID
DrawOsCard (
  IN UNIXNU_UI            *Ui,
  IN CONST UNIXNU_ENTRY   *Entry,
  IN UINTN                X,
  IN UINTN                Y,
  IN BOOLEAN              Selected
  )
{
  UINTN                          BufW;
  UINTN                          BufH;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINTN                          WellX;
  UINTN                          WellY;
  PICKER_OS_ICON_ID              IconId;
  CHAR16                         Fit[64];
  UINTN                          Tw;
  UINTN                          Ty;

  BufW = PICKER_CARD_W;
  BufH = PICKER_CARD_H + PICKER_CARD_IND_H;
  if ((X + BufW > Ui->Width) || (Y + BufH > Ui->Height)) {
    return;
  }

  Buf = AllocatePool (BufW * BufH * sizeof (*Buf));
  if (Buf == NULL) {
    return;
  }

  BufFill (Buf, BufW * BufH, mBg);
  BufDrawRoundRect (
    Buf,
    BufW,
    BufH,
    0,
    0,
    (INTN)PICKER_CARD_W,
    (INTN)PICKER_CARD_H,
    (INTN)PICKER_CARD_RADIUS,
    Selected ? mCardSel : mCardIdle,
    Selected ? mBorderSel : mBorderIdle,
    Selected ? 6 : 2
    );

  WellX = (PICKER_CARD_W - PICKER_WELL_SIZE) / 2U;
  WellY = 88U;
  BufDrawRoundRect (
    Buf,
    BufW,
    BufH,
    (INTN)WellX,
    (INTN)WellY,
    (INTN)PICKER_WELL_SIZE,
    (INTN)PICKER_WELL_SIZE,
    (INTN)PICKER_WELL_RADIUS,
    Selected ? mWellSel : mWellIdle,
    mBg,
    0
    );

  IconId = OsIconForEntry (Entry);
  BufDrawIcon (
    Buf,
    BufW,
    BufH,
    (INTN)(WellX + (PICKER_WELL_SIZE - PICKER_OS_ICON_SIZE) / 2U),
    (INTN)(WellY + (PICKER_WELL_SIZE - PICKER_OS_ICON_SIZE) / 2U),
    &gPickerOsIcons[IconId],
    Selected ? mFgBright : mFgMuted,
    Selected ? mIconAccSel : mIconAccIdle
    );

  FitTextEllipsis (&gPickerFontLarge, Entry->Title, PICKER_CARD_W - 64U, Fit, ARRAY_SIZE (Fit));
  Tw = MeasureText (&gPickerFontLarge, Fit);
  Ty = WellY + PICKER_WELL_SIZE + 62U;
  BufDrawText (
    Buf,
    BufW,
    BufH,
    (INTN)((PICKER_CARD_W - Tw) / 2U),
    (INTN)Ty,
    &gPickerFontLarge,
    Fit,
    Selected ? mFgBright : mFgMuted
    );

  if (Selected) {
    UINTN  IndW = 112U;
    UINTN  IndH = 12U;
    BufDrawRoundRect (
      Buf,
      BufW,
      BufH,
      (INTN)((PICKER_CARD_W - IndW) / 2U),
      (INTN)(PICKER_CARD_H + 40U),
      (INTN)IndW,
      (INTN)IndH,
      6,
      mFgBright,
      mBg,
      0
      );
  }

  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, X, Y, BufW, BufH, 0);
  FreePool (Buf);
}

STATIC VOID
DrawUtilPill (
  IN UNIXNU_UI            *Ui,
  IN CONST UNIXNU_CONFIG  *Config,
  IN UINTN                EntryIndex,
  IN UINTN                X,
  IN UINTN                Y,
  IN UINTN                W,
  IN BOOLEAN              Selected
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  PICKER_LANG                    Lang;
  PICKER_UTIL_ICON_ID            IconId;
  CONST CHAR16                   *Label;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fg;
  UINTN                          Iy;
  UINTN                          Ty;

  if ((W == 0) || (X + W > Ui->Width) || (Y + PICKER_PILL_H > Ui->Height)) {
    return;
  }

  Buf = AllocatePool (W * PICKER_PILL_H * sizeof (*Buf));
  if (Buf == NULL) {
    return;
  }

  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;
  if (EntryIndex == Config->EntryCount) {
    IconId = PickerUtilLang;
    Label  = PickerStr (Lang, PICKER_STR_ACT_LANG_SWITCH);
  } else {
    IconId = UtilIconForEntry (&Config->Entries[EntryIndex]);
    Label  = UtilLabelForEntry (&Config->Entries[EntryIndex], Lang);
  }

  Fg = Selected ? mBg : mFgMuted;
  BufFill (Buf, W * PICKER_PILL_H, mBg);
  BufDrawRoundRect (
    Buf,
    W,
    PICKER_PILL_H,
    0,
    0,
    (INTN)W,
    (INTN)PICKER_PILL_H,
    (INTN)(PICKER_PILL_H / 2U),
    Selected ? mPillSel : mPillIdle,
    Selected ? mPillSel : mBorderIdle,
    2
    );

  Iy = (PICKER_PILL_H - PICKER_UTIL_ICON_SIZE) / 2U;
  BufDrawIcon (
    Buf,
    W,
    PICKER_PILL_H,
    (INTN)PICKER_PILL_PAD_X,
    (INTN)Iy,
    &gPickerUtilIcons[IconId],
    Fg,
    Fg
    );

  Ty = (PICKER_PILL_H > gPickerFontSmall.LineHeight) ? ((PICKER_PILL_H - gPickerFontSmall.LineHeight) / 2U) : 0U;
  BufDrawText (
    Buf,
    W,
    PICKER_PILL_H,
    (INTN)(PICKER_PILL_PAD_X + PICKER_UTIL_ICON_SIZE + 22U),
    (INTN)Ty,
    &gPickerFontSmall,
    Label,
    Fg
    );

  Ui->Gop->Blt (Ui->Gop, Buf, EfiBltBufferToVideo, 0, 0, X, Y, W, PICKER_PILL_H, 0);
  FreePool (Buf);
}

/* ---------------------------------------------------------------------------
 * Public UiPicker entry points called by Ui.c and Menu.c
 * --------------------------------------------------------------------------- */

VOID
UniXNUUiPickerInit (
  IN  UNIXNU_CONFIG  *Config,
  OUT UNIXNU_UI      *Ui
  )
{
  PICKER_LAYOUT  L;

  Ui->Lang           = (UINT8)ErhaiLangLoad ();
  Ui->PickerFallback = FALSE;
  Ui->PickerHasLang  = TRUE;
  Ui->PickerInTools  = FALSE;
  Ui->Scale          = (Config->Scale > 0U) ? Config->Scale : MAX ((UINTN)1, Ui->Height / 540U);

  /* Evaluate full layout up front so fallback is decided before Main.c formats notices. */
  ComputeLayout (Ui, Config, &L);
  if (!L.Valid) {
    Ui->PickerFallback = TRUE;
    Ui->PickerHasLang  = FALSE;
  }
}

BOOLEAN
UniXNUUiPickerIsActive (
  IN CONST UNIXNU_UI  *Ui
  )
{
  return (Ui->Mode == UniXNUUiGraphics) &&
         (Ui->Theme == UniXNUThemePicker) &&
         !Ui->PickerFallback;
}

VOID
UniXNUUiPickerDrawFrame (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config
  )
{
  PICKER_LAYOUT  L;

  ComputeLayout (Ui, Config, &L);
  if (!L.Valid) {
    Ui->PickerFallback = TRUE;
    Ui->PickerHasLang  = FALSE;
    return;
  }

  Ui->PickerFallback = FALSE;
  Ui->VisibleRows    = Config->EntryCount;
  Ui->MenuTop        = L.CardY;
  Ui->FooterTop      = L.HintY;
  Ui->ContentTop     = L.StatusY;
  Ui->ContentBottom  = L.RuleY;

  GopFillRect (Ui, 0, 0, Ui->Width, Ui->Height, mBg);
  DrawTopBar (Ui, Config);
  DrawNoticeSubBanner (Ui, Config, &L);
  if (Ui->Width > 640U) {
    GopFillRect (Ui, 320U, L.RuleY, Ui->Width - 640U, 2U, mRule);
  }
}

VOID
UniXNUUiPickerDrawEntry (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN UINTN          Index,
  IN BOOLEAN        Selected
  )
{
  PICKER_LAYOUT  L;
  UINTN          i;

  ComputeLayout (Ui, Config, &L);
  if (!L.Valid) {
    return;
  }

  for (i = 0; i < L.OsCount; ++i) {
    if (L.OsIndices[i] == Index) {
      DrawOsCard (
        Ui,
        &Config->Entries[Index],
        L.CardStartX + i * (PICKER_CARD_W + L.CardGap),
        L.CardY,
        Selected
        );
      return;
    }
  }

  for (i = 0; i < L.UtilCount; ++i) {
    if (L.UtilIndices[i] == Index) {
      DrawUtilPill (Ui, Config, Index, L.PillX[i], L.PillY, L.PillW[i], Selected);
      return;
    }
  }
}

VOID
UniXNUUiPickerDrawStatus (
  IN UNIXNU_UI      *Ui,
  IN UINTN          Line,
  IN CONST CHAR16   *Text
  )
{
  UINTN  StatusY;
  UINTN  NoticeY;
  UINTN  HintY;

  if (Ui->PickerFallback) {
    return;
  }

  PickerVerticalAnchors (Ui->Height, &StatusY, &NoticeY, &HintY);
  (VOID)NoticeY;

  if (Line == 0) {
    BlitTextBand (Ui, StatusY, gPickerFontLarge.LineHeight + 16U, &gPickerFontLarge, Text, mFgBright);
  } else if (Line == 1) {
    BlitTextBand (Ui, HintY, gPickerFontSmall.LineHeight + 16U, &gPickerFontSmall, Text, mFgDim);
  }
}

VOID
UniXNUUiPickerRedrawLangRegion (
  IN UNIXNU_UI      *Ui,
  IN UNIXNU_CONFIG  *Config,
  IN UINTN          Selected
  )
{
  PICKER_LAYOUT  L;
  UINTN          i;

  ComputeLayout (Ui, Config, &L);
  if (!L.Valid) {
    Ui->PickerFallback = TRUE;
    Ui->PickerHasLang  = FALSE;
    return;
  }

  DrawNoticeSubBanner (Ui, Config, &L);
  GopFillRect (Ui, 0, L.PillY - 8U, Ui->Width, PICKER_PILL_H + 16U, mBg);
  for (i = 0; i < L.UtilCount; ++i) {
    UINTN  EIdx = L.UtilIndices[i];
    DrawUtilPill (Ui, Config, EIdx, L.PillX[i], L.PillY, L.PillW[i], EIdx == Selected);
  }
}

VOID
UniXNUUiPickerDrawConfirm (
  IN UNIXNU_UI      *Ui,
  IN CONST CHAR16   *Question,
  IN CONST CHAR16   *ChoiceText OPTIONAL,
  IN CONST CHAR16   *HintText
  )
{
  UINTN  StatusY;
  UINTN  ChoiceY;
  UINTN  HintY;

  if (Ui->PickerFallback) {
    return;
  }

  PickerVerticalAnchors (Ui->Height, &StatusY, &ChoiceY, &HintY);

  BlitTextBand (Ui, StatusY, gPickerFontLarge.LineHeight + 16U, &gPickerFontLarge, Question, mFgBright);
  BlitTextBand (
    Ui,
    ChoiceY,
    gPickerFontSmall.LineHeight + 16U,
    &gPickerFontSmall,
    (ChoiceText != NULL) ? ChoiceText : L"",
    mAmber
    );
  BlitTextBand (Ui, HintY, gPickerFontSmall.LineHeight + 16U, &gPickerFontSmall, HintText, mFgDim);
}

VOID
UniXNUUiPickerFormatCountdown (
  IN  CONST UNIXNU_UI      *Ui,
  IN  CONST UNIXNU_CONFIG  *Config,
  IN  UINTN                TargetIndex,
  IN  BOOLEAN              Terminal,
  IN  INTN                 RemainingMs,
  OUT CHAR16               *Out,
  IN  UINTN                OutBytes
  )
{
  PICKER_LANG  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;

  if (RemainingMs < 0) {
    UnicodeSPrint (Out, OutBytes, L"%s", PickerStr (Lang, PICKER_STR_SELECT_OS));
    return;
  }

  UINT32  Sec = (UINT32)((RemainingMs + 999) / 1000);
  if (Terminal) {
    if (Lang == PickerLangZh) {
      UnicodeSPrint (Out, OutBytes, L"%u%s", Sec, PickerStr (Lang, PICKER_STR_RECOVERY_SUFFIX));
    } else {
      UnicodeSPrint (
        Out,
        OutBytes,
        L"%s%u%s",
        PickerStr (Lang, PICKER_STR_RECOVERY_PREFIX),
        Sec,
        PickerStr (Lang, PICKER_STR_RECOVERY_SUFFIX)
        );
    }
    return;
  }

  CONST CHAR16  *Title = Config->Entries[TargetIndex].Title;
  if (Lang == PickerLangZh) {
    UnicodeSPrint (Out, OutBytes, L"%u%s%s", Sec, PickerStr (Lang, PICKER_STR_BOOTING_IN), Title);
  } else {
    UnicodeSPrint (
      Out,
      OutBytes,
      L"%s%s%s%u%s",
      PickerStr (Lang, PICKER_STR_BOOTING_PREFIX),
      Title,
      PickerStr (Lang, PICKER_STR_BOOTING_IN),
      Sec,
      PickerStr (Lang, PICKER_STR_BOOTING_UNIT)
      );
  }
}

CONST CHAR16 *
UniXNUUiPickerKeyHint (
  IN CONST UNIXNU_UI  *Ui,
  IN BOOLEAN          HasInput,
  IN BOOLEAN          CountdownActive
  )
{
  PICKER_LANG  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;

  if (!HasInput) {
    return PickerStr (Lang, PICKER_STR_HINT_NO_INPUT);
  }
  return CountdownActive
         ? PickerStr (Lang, PICKER_STR_HINT_COUNTDOWN)
         : PickerStr (Lang, PICKER_STR_HINT_PAUSED);
}

VOID
UniXNUUiPickerFormatNotice (
  IN  CONST UNIXNU_UI  *Ui,
  IN  BOOLEAN          Cancelled,
  IN  CONST CHAR16     *Title,
  IN  EFI_STATUS       Status,
  OUT CHAR16           *Out,
  IN  UINTN            OutBytes
  )
{
  PICKER_LANG  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;

  if (Cancelled) {
    UnicodeSPrint (
      Out,
      OutBytes,
      L"%s%s%s",
      PickerStr (Lang, PICKER_STR_NOTICE_CANCELLED_PRE),
      Title,
      PickerStr (Lang, PICKER_STR_NOTICE_CANCELLED_POST)
      );
  } else {
    UnicodeSPrint (
      Out,
      OutBytes,
      L"%s%s%s%r",
      PickerStr (Lang, PICKER_STR_NOTICE_RETURNED_PRE),
      Title,
      PickerStr (Lang, PICKER_STR_NOTICE_RETURNED_MID),
      Status
      );
  }
}

CONST CHAR16 *
UniXNUUiPickerConfirmStr (
  IN CONST UNIXNU_UI  *Ui,
  IN UINTN            Kind
  )
{
  PICKER_LANG  Lang = (Ui->Lang == PickerLangZh) ? PickerLangZh : PickerLangEn;

  if (Kind == 0U) {
    return PickerStr (Lang, PICKER_STR_CANCEL);
  }
  if (Kind == 1U) {
    return PickerStr (Lang, PICKER_STR_CONFIRM_CHOICES_HINT);
  }
  return PickerStr (Lang, PICKER_STR_CONFIRM_YESNO_HINT);
}
