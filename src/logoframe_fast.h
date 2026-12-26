#ifndef LOGOFRAME_FAST_H
#define LOGOFRAME_FAST_H

#include "logoset.h"

// 1 フレームのロゴ計算の AVX2 版。結果は LogoCalc_getdif と完全に一致する。
//
// 使えない場合（AVX2 の無い CPU、想定範囲外の値を持つロゴデータ、環境変数
// LOGOFRAME_NOSIMD の指定）は LogoFast_create が NULL を返し、呼び出し側は
// 元の処理を使う。
typedef struct LOGO_FASTREC LOGO_FASTREC;

LOGO_FASTREC *LogoFast_create(const LOGO_PARAMREC *plogop);
void LogoFast_free(LOGO_FASTREC *fast);

// エッジ検出（LogoCalc_getdif のうち有効データ数の補正より前の部分）
void LogoFast_edge(const LOGO_FASTREC *fast, const LOGO_PARAMREC *plogop,
		const LOGO_THRESREC *plogot, const unsigned char *data, int pitch,
		LOGO_CALCREC *plogoc[2], LOGO_VCCALCREC *pvc[2]);

// エリア検出用ヒストグラム。field: 0=plogoc1 1=plogoc2
void LogoFast_area(const LOGO_FASTREC *fast, const LOGO_PARAMREC *plogop,
		const LOGO_THRESREC *plogot, const unsigned char *data, int pitch,
		LOGO_CALCREC *plogoc, int field);

#endif
