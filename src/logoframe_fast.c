//====================================================================
// 1 フレームのロゴ計算の AVX2 版
//
// 計算対象の画素だけを行ごとの一覧にしておき、8 画素ずつ処理する。
// 判定の分岐は LogoCalc_getdif_pix の if の並びをそのままマスクに直したもの。
//
// float の除算が正確に丸められることを前提にしているので、このファイルは
// -ffast-math でコンパイルしてはいけない（Makefile で外している）。
//====================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "logo.h"
#include "logoset.h"
#include "logoframe_fast.h"

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define LOGOFAST_X86 1
#endif

#ifdef __FAST_MATH__
#error "logoframe_fast.c must not be compiled with -ffast-math"
#endif

#ifndef LOGOFAST_X86

LOGO_FASTREC *LogoFast_create(const LOGO_PARAMREC *){ return NULL; }
void LogoFast_free(LOGO_FASTREC *){}
void LogoFast_edge(const LOGO_FASTREC *, const LOGO_PARAMREC *, const LOGO_THRESREC *,
		const unsigned char *, int, LOGO_CALCREC *[2], LOGO_VCCALCREC *[2]){}
void LogoFast_area(const LOGO_FASTREC *, const LOGO_PARAMREC *, const LOGO_THRESREC *,
		const unsigned char *, int, LOGO_CALCREC *, int){}

#else

#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#define AVX2 __attribute__((target("avx2")))
#define AVX2_INLINE __attribute__((target("avx2"), always_inline)) inline

extern int LogoCalc_getdif_vccalc(LOGO_VCCALCREC *pvc, const LOGO_CALCREC *plogoc, int type);

static const int INTERVAL = 2;			// LogoCalc_getdif と同じ画素間隔
static const int DPYSMIN = 100;			// LogoCalc_getdif_pix の thres_dpysmin

// 8 画素分の固定値。d0_rev = (d0*16000 + add0) / div0
struct EdgeBlock {
	short x[8];							// ロゴ左端からの位置
	int   valid[8];						// 端数の埋め草は 0
	float div0[8];						// 1000 - dp_y0
	int   add0[8];						// (1000 - dp_y0)/2 - y0*dp_y0
	int   mul1[8];						// 1000 - dp_y1
	int   add1[8];						// y1*dp_y1 + 500
	int   dp0[8], dp1[8];
	int   most0[8], most1[8];			// |most_logo_y - y| 
};

struct AreaPixel {
	short x, y;
	short bits;							// 対象エリア（LOGO_AREANUM ビット）
};

struct AreaList {
	std::vector<AreaPixel> off;			// 背景
	std::vector<AreaPixel> on;			// ロゴ
	std::vector<float> div0;			// on と同じ並び（8 の倍数まで埋める）
	std::vector<int> add0;
};

struct LOGO_FASTREC {
	std::vector<EdgeBlock> col, row;
	std::vector<int> col_end, row_end;	// 各行の終端ブロック番号
	AreaList area[2];
};

// d0_rev の分子が 1.2e7 以下なら float で正確に表せ、商の丸め誤差（最大で
// 商 x 2^-24 < 0.72/div0）が隣の整数まで（1/div0 以上）届かないので、切り捨て
// 結果は整数除算と一致する。輝度値は不透明度が小さいと数万にもなるため、値
// そのものではなく積で確かめる。
static const int NUM_MAX = 12000000;

static bool inverse_in_range(int dp, int y){
	return dp <= LOGO_MAX_DP - 10 && dp >= -LOGO_MAX_DP &&
		abs(y * dp) + 255 * 16 * LOGO_MAX_DP + LOGO_MAX_DP <= NUM_MAX;
}

static bool pair_in_range(int dp0, int y0, int dp1, int y1){
	if (!inverse_in_range(dp0, y0) || !inverse_in_range(dp1, y1)) return false;
	// d0_rev * (1000 - dp_y1) + ... が int32 に収まること
	return (double)NUM_MAX / (LOGO_MAX_DP - dp0) * (LOGO_MAX_DP - dp1) + NUM_MAX < 2.0e9;
}

static bool build_edges(const LOGO_PARAMREC *p, const char *flag, long step,
		std::vector<EdgeBlock> *blocks, std::vector<int> *ends){
	for(int i=0; i<p->yh; i++){
		int k = 8;
		for(int j=0; j<p->yw; j++){
			const long n0 = (long)i * p->yw + j;
			if (flag[n0] <= 0) continue;
			const long n1 = n0 + step;
			if (!pair_in_range(p->dp_y[n0], p->y[n0], p->dp_y[n1], p->y[n1])) return false;
			if (k == 8){
				EdgeBlock b;
				memset(&b, 0, sizeof(b));
				for(int m=0; m<8; m++){
					b.x[m] = (short) j;			// 埋め草も同じ画素を読む
					b.div0[m] = 1.0f;
				}
				blocks->push_back(b);
				k = 0;
			}
			EdgeBlock &b = blocks->back();
			const int dp0 = p->dp_y[n0], y0 = p->y[n0];
			const int dp1 = p->dp_y[n1], y1 = p->y[n1];
			b.x[k] = (short) j;
			b.valid[k] = -1;
			b.div0[k] = (float)(LOGO_MAX_DP - dp0);
			b.add0[k] = (LOGO_MAX_DP - dp0)/2 - y0 * dp0;
			b.mul1[k] = LOGO_MAX_DP - dp1;
			b.add1[k] = y1 * dp1 + LOGO_MAX_DP/2;
			b.dp0[k] = dp0;
			b.dp1[k] = dp1;
			b.most0[k] = abs(p->most_logo_y - ((y0+8) >> 4));
			b.most1[k] = abs(p->most_logo_y - ((y1+8) >> 4));
			k++;
		}
		ends->push_back((int) blocks->size());
	}
	return true;
}

static bool build_area(const LOGO_PARAMREC *p, AreaList area[2]){
	for(int i=0; i<p->yh; i++){
		AreaList &a = area[(p->yy + i) % 2 != 0 ? 1 : 0];
		for(int j=0; j<p->yw; j++){
			const long n = (long)i * p->yw + j;
			if (p->area_y[n] <= 0) continue;
			AreaPixel px;
			px.x = (short) j;
			px.y = (short) i;
			px.bits = (short)((p->area_y[n] >> 8) & ((1 << LOGO_AREANUM) - 1));
			if (px.bits == 0) continue;
			if ((p->area_y[n] & 0x3) == 1){
				a.off.push_back(px);
			}
			else if ((p->area_y[n] & 0x3) == 2){
				if (!inverse_in_range(p->dp_y[n], p->y[n])) return false;
				const int dp = p->dp_y[n];
				a.on.push_back(px);
				a.div0.push_back((float)(LOGO_MAX_DP - dp));
				a.add0.push_back((LOGO_MAX_DP - dp)/2 - p->y[n] * dp);
			}
		}
	}
	for(int f=0; f<2; f++){
		while(area[f].div0.size() % 8 != 0){
			area[f].div0.push_back(1.0f);
			area[f].add0.push_back(0);
		}
	}
	return true;
}

#ifdef _MSC_VER
// MSVC のランタイムには __builtin_cpu_supports の実体が無い
__attribute__((target("xsave"))) static bool has_avx2(){
	int r[4];
	__cpuid(r, 0);
	if (r[0] < 7) return false;
	__cpuidex(r, 1, 0);
	const int need = (1 << 27) | (1 << 28);		// OSXSAVE, AVX
	if ((r[2] & need) != need || (_xgetbv(0) & 6) != 6) return false;
	__cpuidex(r, 7, 0);
	return (r[1] & (1 << 5)) != 0;
}
#else
static bool has_avx2(){
	__builtin_cpu_init();
	return __builtin_cpu_supports("avx2");
}
#endif

LOGO_FASTREC *LogoFast_create(const LOGO_PARAMREC *plogop){
	if (!has_avx2() || getenv("LOGOFRAME_NOSIMD") != NULL ||
		plogop->yy < 0 || plogop->yx < 0){
		return NULL;
	}
	LOGO_FASTREC *fast = new LOGO_FASTREC;
	if (!build_edges(plogop, plogop->dif_y_col, INTERVAL, &fast->col, &fast->col_end) ||
		!build_edges(plogop, plogop->dif_y_row, (long)plogop->yw * INTERVAL,
			&fast->row, &fast->row_end) ||
		!build_area(plogop, fast->area)){
		delete fast;
		return NULL;
	}
	return fast;
}

void LogoFast_free(LOGO_FASTREC *fast){
	delete fast;
}

//---------------------------------------------------------------------
// AVX2 の小道具（マスクは全ビット 1 = 真）
//---------------------------------------------------------------------
typedef __m256i V;
AVX2_INLINE V vset(int a){ return _mm256_set1_epi32(a); }
AVX2_INLINE V vload(const void *p){ return _mm256_loadu_si256((const V *)p); }
AVX2_INLINE V gt(V a, V b){ return _mm256_cmpgt_epi32(a, b); }
AVX2_INLINE V eq(V a, V b){ return _mm256_cmpeq_epi32(a, b); }
AVX2_INLINE V and_(V a, V b){ return _mm256_and_si256(a, b); }
AVX2_INLINE V or_(V a, V b){ return _mm256_or_si256(a, b); }
AVX2_INLINE V not_and(V a, V b){ return _mm256_andnot_si256(a, b); }	// ~a & b
AVX2_INLINE V add(V a, V b){ return _mm256_add_epi32(a, b); }
AVX2_INLINE V sub(V a, V b){ return _mm256_sub_epi32(a, b); }
AVX2_INLINE V vabs(V a){ return _mm256_abs_epi32(a); }
AVX2_INLINE V vmin(V a, V b){ return _mm256_min_epi32(a, b); }
AVX2_INLINE V clip(V a, V lo, V hi){
	return _mm256_max_epi32(_mm256_min_epi32(a, hi), lo);
}
AVX2_INLINE V div_trunc(V a, __m256 b){		// C の整数除算と同じ 0 方向への丸め
	return _mm256_cvttps_epi32(_mm256_div_ps(_mm256_cvtepi32_ps(a), b));
}
AVX2_INLINE int hsum(V a){
	__m128i s = _mm_add_epi32(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1));
	s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0x4e));
	s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0xb1));
	return _mm_cvtsi128_si32(s);
}

// LogoCalc_getdif_pix の前半（予測値と、どの判定に進むか）
struct PixState {
	V d1, d1s, d1r;			// ymax で頭打ちにした値
	V d1_rev;				// 予測値 x16
	V dif, adif;			// d1r - d1s
	V a_s, a_r;				// |d1 - d1s|, |d1 - d1r|
	V skip5;				// 影部分の判定（cnts_logo*）に進む画素
	V rest;					// 通常の判定に進む画素
};

AVX2_INLINE PixState pix_state(V data0, V data1, const EdgeBlock &b,
		V ymax, V yedge, int yoffedg){
	PixState s;
	const V zero = _mm256_setzero_si256();
	const V top = vset(255 << 4);
	const V d0_src = _mm256_slli_epi32(data0, 4);
	V d0_rev = div_trunc(
		add(_mm256_mullo_epi32(d0_src, vset(LOGO_MAX_DP)), vload(b.add0)),
		_mm256_loadu_ps(b.div0));
	V n1 = add(_mm256_mullo_epi32(d0_rev, vload(b.mul1)), vload(b.add1));
	// 後で 0〜4080 に丸めるので、先に float の正確な範囲へ収めてよい
	n1 = clip(n1, zero, vset(4200000));
	s.d1_rev = _mm256_min_epi32(div_trunc(n1, _mm256_set1_ps((float)LOGO_MAX_DP)), top);
	d0_rev = clip(d0_rev, zero, top);

	s.d1  = vmin(data1, ymax);
	s.d1s = vmin(data0, ymax);
	s.d1r = vmin(_mm256_srai_epi32(add(s.d1_rev, vset(8)), 4), ymax);
	s.dif  = sub(s.d1r, s.d1s);
	s.adif = vabs(s.dif);
	s.a_s  = vabs(sub(s.d1, s.d1s));
	s.a_r  = vabs(sub(s.d1, s.d1r));

	const V c0 = vabs(sub(d0_src, d0_rev));
	const V c1 = vabs(sub(d0_rev, s.d1_rev));
	const V c0ge = gt(c0, vset(15));
	const V c1ge = gt(c1, vset(15));
	const V much0 = not_and(gt(c1, add(c0, c0)), c0ge);
	const V much1 = not_and(gt(c0, add(c1, c1)), c1ge);
	const V most0 = vload(b.most0), most1 = vload(b.most1);
	const V m0_2 = gt(most0, vset(2)), m1_2 = gt(most1, vset(2));
	const V m0_32 = gt(most0, vset(32)), m1_32 = gt(most1, vset(32));
	const V sh0 = gt(vset(DPYSMIN), vload(b.dp0));
	const V sh1 = gt(vset(DPYSMIN), vload(b.dp1));
	const V lt10 = gt(vset(10), s.adif), lt14 = gt(vset(14), s.adif);

	const V bright = and_(and_(gt(data0, ymax), gt(data1, ymax)),
		gt(s.d1r, sub(ymax, vset(2))));
	const V edge = and_(and_(gt(data0, yedge), gt(data1, yedge)),
		gt(s.d1r, sub(yedge, vset(10))));
	const V weak = and_(lt10, or_(and_(c0ge, m0_2), and_(c1ge, m1_2)));
	const V shadow = and_(lt14, or_(
		and_(and_(sh0, much0), m0_2), and_(and_(sh1, much1), m1_2)));
	const V drop = or_(or_(bright, edge), or_(weak, shadow));
	const V five = or_(
		and_(and_(or_(lt14, sh0), much0), m0_32),
		and_(and_(or_(lt14, sh1), much1), m1_32));
	const V valid = not_and(drop, vload(b.valid));
	s.skip5 = and_(valid, five);
	s.rest = not_and(five, valid);
	if (yoffedg < 255){
		const V six = and_(and_(gt(vset(4), s.a_s), c0ge),
			or_(and_(sh0, m0_32), and_(sh1, m1_32)));
		s.rest = not_and(six, s.rest);
	}
	return s;
}

// 小振幅側の 3 段階（s1: 差 6 以上、s2: 微差 56 以上、s3: 微差 ydif 以上）
struct SmallState { V s1, s2, s3, s4; };

AVX2_INLINE SmallState small_state(const PixState &s, V small, V ymax, V ydif){
	SmallState r;
	const V fine = vabs(sub(vmin(s.d1_rev, _mm256_slli_epi32(ymax, 4)),
		_mm256_slli_epi32(s.d1s, 4)));
	const V over = not_and(gt(ydif, fine), small);			// fine >= ydif
	r.s1 = and_(small, gt(s.adif, vset(5)));
	r.s2 = not_and(r.s1, and_(over, gt(fine, vset(55))));
	r.s3 = and_(not_and(or_(r.s1, r.s2), over), gt(ydif, _mm256_setzero_si256()));
	r.s4 = not_and(or_(or_(r.s1, r.s2), r.s3), small);
	return r;
}

// フィールドごとに行をまたいで足し込む値
struct Sums {
	V mv, st, opp, offedg, f_offedg, s_off, s_on;
	V a_off, a_on, a_dif, a_num;
};

AVX2 static void edge_pass(const std::vector<EdgeBlock> &blocks, const std::vector<int> &ends,
		const LOGO_PARAMREC *p, const LOGO_THRESREC *t,
		const unsigned char *data, int pitch, long step1, int vctype,
		LOGO_CALCREC *plogoc[2], LOGO_VCCALCREC *pvc[2]){
	const V zero = _mm256_setzero_si256();
	const V ymax = vset(t->thres_ymax), yedge = vset(t->thres_yedge);
	const V ydif = vset(t->thres_ydif), yoff = vset(t->thres_yoffedg);
	const int yoffedg = t->thres_yoffedg;
	const V step = vset((int) plogoc[0]->fade_calcstep);
	Sums sums[2];
	memset(sums, 0, sizeof(sums));

	const unsigned char *line = data + (long)p->yy * pitch + p->yx;
	int k = 0;
	for(int i=0; i<p->yh; i++, line += pitch){
		const int field = (p->yy + i) % 2;
		LOGO_CALCREC *pc = plogoc[field];
		Sums &a = sums[field];
		V r_off = zero, r_on = zero, r_foff = zero, r_fon = zero;

		LogoCalc_getdif_vccalc(pvc[field], pc, 1);
		for(; k<ends[i]; k++){
			const EdgeBlock &b = blocks[k];
			unsigned char g0[8], g1[8];
			for(int m=0; m<8; m++){
				g0[m] = line[b.x[m]];
				g1[m] = line[b.x[m] + step1];
			}
			const V data0 = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)g0));
			const V data1 = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)g1));
			const PixState s = pix_state(data0, data1, b, ymax, yedge, yoffedg);

			// 影部分
			if (yoffedg >= 255){
				const V off = gt(vset(4), s.a_s);
				a.s_off = sub(a.s_off, and_(s.skip5, off));
				a.s_on  = sub(a.s_on, and_(s.skip5, not_and(off, gt(vset(5), s.a_r))));
			}

			const V opp = or_(
				and_(gt(s.d1s, s.d1), gt(s.d1r, s.d1s)),
				and_(gt(s.d1, s.d1s), gt(s.d1s, s.d1r)));
			const V offedg = or_(gt(data0, yoff), gt(data1, yoff));
			const V big = and_(s.rest, gt(s.adif, vset(9)));
			const V small = not_and(big, s.rest);
			V chk = zero;

			if (!_mm256_testz_si256(big, big)){
				const V off = and_(big, gt(vset(4), s.a_s));
				const V on  = not_and(off, and_(big, gt(vset(5), s.a_r)));
				const V mv  = not_and(or_(off, on), big);
				r_off = sub(r_off, off);
				r_on  = sub(r_on, on);
				a.mv  = sub(a.mv, mv);
				a.offedg = sub(a.offedg, and_(off, offedg));
				chk = and_(mv, opp);

				// フェード用ヒストグラム
				const V half = _mm256_srai_epi32(
					add(s.dif, _mm256_srli_epi32(s.dif, 31)), 1);	// dif/2（0 方向）
				const V num = add(_mm256_mullo_epi32(sub(s.d1, s.d1s), step), half);
				const __m256 den = _mm256_cvtepi32_ps(_mm256_blendv_epi8(vset(1), s.dif, big));
				const V val = add(div_trunc(num, den), vset(LOGO_FADE_OFST));
				const V in = and_(big, and_(gt(val, vset(-1)), gt(vset(LOGO_FADE_MAXLEVEL), val)));
				int idx[8];
				_mm256_storeu_si256((V *)idx, val);
				unsigned bits = (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(in));
				while(bits != 0){
					pc->hist_y[idx[__builtin_ctz(bits)]] += 1;
					bits &= bits - 1;
				}
			}

			if (!_mm256_testz_si256(small, small)){
				const SmallState q = small_state(s, small, ymax, ydif);
				const V same = eq(s.d1, s.d1s);
				const V off = or_(or_(
					and_(q.s1, gt(vset(3), s.a_s)),
					and_(q.s2, and_(same, gt(s.a_r, vset(2))))),
					and_(q.s3, same));
				const V on = not_and(off, or_(or_(
					and_(q.s1, gt(vset(3), s.a_r)),
					and_(q.s2, and_(gt(s.a_s, vset(1)), gt(vset(4), s.a_r)))),
					and_(q.s3, gt(vset(2), s.a_r))));
				r_foff = sub(r_foff, off);
				r_fon  = sub(r_fon, on);
				a.f_offedg = sub(a.f_offedg, and_(off, offedg));
				a.st = sub(a.st, q.s4);
				chk = or_(chk, and_(not_and(or_(off, on), small), opp));

				// 小振幅フェード
				const V dp0 = vload(b.dp0), dp1 = vload(b.dp1);
				const V src = _mm256_slli_epi32(data0, 4);
				const V up = and_(and_(gt(dp1, dp0), gt(sub(s.d1_rev, src), vset(47))),
					and_(gt(s.d1, sub(s.d1s, vset(4))), gt(add(s.d1r, vset(4)), s.d1)));
				const V dn = and_(and_(gt(dp0, dp1), gt(sub(src, s.d1_rev), vset(47))),
					and_(gt(s.d1, sub(s.d1r, vset(4))), gt(add(s.d1s, vset(4)), s.d1)));
				const V any = and_(small, or_(up, dn));
				a.a_off = add(a.a_off, and_(any, _mm256_blendv_epi8(data0, data1, dn)));
				a.a_on  = add(a.a_on,  and_(any, _mm256_blendv_epi8(data1, data0, dn)));
				a.a_dif = add(a.a_dif, and_(any,
					_mm256_blendv_epi8(s.dif, sub(zero, s.dif), dn)));
				a.a_num = sub(a.a_num, any);
			}

			// 画素を入れ替えた確認（元の処理は yoffedg に thres_dpysmin を渡している）
			if (!_mm256_testz_si256(chk, chk)){
				const PixState o = pix_state(data1, data0, b, ymax, yedge, DPYSMIN);
				const V osmall = and_(and_(o.rest, chk), gt(vset(10), o.adif));
				const SmallState q = small_state(o, osmall, ymax, ydif);
				const V on = or_(or_(
					and_(q.s1, gt(vset(3), o.a_r)),
					and_(q.s2, and_(gt(o.a_s, vset(1)), gt(vset(4), o.a_r)))),
					and_(q.s3, not_and(eq(o.d1, o.d1s), gt(vset(2), o.a_r))));
				a.opp = sub(a.opp, on);
			}
		}
		pc->cnt_logooff  += hsum(r_off);
		pc->cnt_logoon   += hsum(r_on);
		pc->cntf_logooff += hsum(r_foff);
		pc->cntf_logoon  += hsum(r_fon);
		LogoCalc_getdif_vccalc(pvc[field], pc, vctype);
	}

	for(int f=0; f<2; f++){
		LOGO_CALCREC *pc = plogoc[f];
		const Sums &a = sums[f];
		pc->cnt_logomv    += hsum(a.mv);
		pc->cntf_logost   += hsum(a.st);
		pc->cntopp_logoon += hsum(a.opp);
		pc->cnt_offedg    += hsum(a.offedg);
		pc->cntf_offedg   += hsum(a.f_offedg);
		pc->cnts_logooff  += hsum(a.s_off);
		pc->cnts_logoon   += hsum(a.s_on);
		pc->sum_areaoff   += hsum(a.a_off);
		pc->sum_areaon    += hsum(a.a_on);
		pc->sum_areadif   += hsum(a.a_dif);
		pc->sum_areanum   += hsum(a.a_num);
	}
}

void LogoFast_edge(const LOGO_FASTREC *fast, const LOGO_PARAMREC *plogop,
		const LOGO_THRESREC *plogot, const unsigned char *data, int pitch,
		LOGO_CALCREC *plogoc[2], LOGO_VCCALCREC *pvc[2]){
	edge_pass(fast->col, fast->col_end, plogop, plogot, data, pitch,
		INTERVAL, 2, plogoc, pvc);
	edge_pass(fast->row, fast->row_end, plogop, plogot, data, pitch,
		(long)pitch * INTERVAL, 3, plogoc, pvc);
}

//---------------------------------------------------------------------
// エリア検出用ヒストグラム（LogoCalc_getdif_areasum 相当）
//---------------------------------------------------------------------
AVX2 void LogoFast_area(const LOGO_FASTREC *fast, const LOGO_PARAMREC *plogop,
		const LOGO_THRESREC *plogot, const unsigned char *data, int pitch,
		LOGO_CALCREC *plogoc, int field){
	const AreaList &a = fast->area[field];
	const unsigned char *base = data + (long)plogop->yy * pitch + plogop->yx;

	for(size_t n=0; n<a.off.size(); n++){
		const AreaPixel &px = a.off[n];
		const int d = base[(long)px.y * pitch + px.x];
		for(unsigned bits = px.bits; bits != 0; bits &= bits - 1){
			LOGO_CALCAREAREC &r = plogoc->area[__builtin_ctz(bits)];
			r.hista_areaoff[d] ++;
			r.num_hista_off ++;
		}
	}
	const int thres = plogot->thres_ymax > plogop->most_logo_y ?
		plogot->thres_ymax : plogop->most_logo_y;
	for(size_t n=0; n<a.on.size(); n+=8){
		const int count = a.on.size() - n < 8 ? (int)(a.on.size() - n) : 8;
		int d[8] = {0}, cal[8];
		for(int m=0; m<count; m++){
			d[m] = base[(long)a.on[n+m].y * pitch + a.on[n+m].x];
		}
		const V rev = clip(div_trunc(
			add(_mm256_mullo_epi32(vload(d), vset(16 * LOGO_MAX_DP)), vload(&a.add0[n])),
			_mm256_loadu_ps(&a.div0[n])), vset(1 << 4), vset(254 << 4));
		_mm256_storeu_si256((V *)cal, _mm256_srai_epi32(add(rev, vset(8)), 4));
		for(int m=0; m<count; m++){
			const int c = d[m] > thres ? d[m] : cal[m];
			for(unsigned bits = a.on[n+m].bits; bits != 0; bits &= bits - 1){
				LOGO_CALCAREAREC &r = plogoc->area[__builtin_ctz(bits)];
				r.hista_areaon[d[m]] ++;
				r.num_hista_on ++;
				r.hista_areacal[c] ++;
			}
		}
	}
}

#endif
