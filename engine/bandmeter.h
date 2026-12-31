/*
 * bandmeter.h : niveau de chaque bande des égaliseurs d'AudioPiRx, repris d'AudioPiTx (mêmes filtres de mesure).
 *
 * Bargraphes des cartes « Égaliseur paramétrique » (4 bandes) et « Égaliseur 10 bandes » de la console : niveau RMS,
 * depuis le dernier relevé, du son qui sort des traitements d'une zone ((G + D) / 2), autour de chaque bande.
 *   cloche  : passe-bande d'une octave à la fréquence de la bande (deux fois de suite) ;
 *   plateau : tout ce qu'il couvre (passe-bas ou passe-haut à sa fréquence).
 * Le son n'est que lu : la sortie reste identique au bit près, mesure en marche ou non. Le moteur n'appelle bm_run que
 * si une page le demande (fichier /run/audiopirx-web/bands récent), sur une seule zone. Vérifié par test_dsp.c.
 */
#ifndef BANDMETER_H
#define BANDMETER_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

#include "eq.h"

#define BM_NV    (1 + (EQ_NG + 3) / 4)  /* vecteurs de quatre filtres : paramétrique (0), 10 bandes (1 et suivants) */
#define BM_BLK   256
#define BM_FLOOR (-120.0)              /* dBFS : rien, ou bande au-delà de 0,45 fs */
_Static_assert(EQ_NB == 4, "un vecteur de mesure pour l'égaliseur paramétrique");

enum { BM_BP, BM_LP, BM_HP };

/* Quatre filtres à la fois (un par voie d'un vecteur), en simple précision, que NEON (Pi 2 et suivants) calcule quatre
 * par quatre. Écart avec le calcul exact : 0,13 dB au pire jusqu'à 96 kHz, 1 dB vers 20 Hz à 192 kHz. */
typedef struct { float b0[4], b1[4], b2[4], a1[4], a2[4]; } bm_coef_t;
typedef struct { float p1[4], p2[4], q1[4], q2[4]; } bm_state_t;

typedef struct {
    double        fs;
    int           zone;                  /* zone mesurée, -1 : aucune */
    int           ng;                    /* bandes mesurables du 10 bandes (centre sous 0,45 fs) */
    int           peq, geq;              /* égaliseurs mesurés (plugin activé) */
    int           shelf[EQ_NB];          /* bandes du paramétrique pour lesquelles c[0] est calculé */
    double        freq[EQ_NB];
    bm_coef_t     c[BM_NV];
    bm_state_t    s[BM_NV];
    double        e[BM_NV][4];           /* énergie depuis le dernier relevé */
    unsigned long frames;
} bandm_t;

/* Filtres du « Audio EQ Cookbook » : passe-bande (0 dB au centre), passe-bas, passe-haut.
 * Dans le grave, le gain d'un passe-bas tient à 1 + a1 + a2, minuscule (4e-7 à 20 Hz et 192 kHz) : arrondis en simple précision,
 * a1 et a2 le faussaient. Les b sont recalés sur les a arrondis : passe-bas à 0 Hz, passe-bande à son sommet (AudioPiTx). */
static inline void bm_design(bm_coef_t *c, int lane, int type, double fs, double f, double q)
{
    const double w = 2.0 * M_PI * fmin(f, fs * 0.45) / fs, cw = cos(w), al = sin(w) / (2.0 * q), a0 = 1.0 + al;
    const double h = type == BM_LP ? 1.0 - cw : 1.0 + cw;
    const double a1 = -2.0 * cw / a0, a2 = (1.0 - al) / a0, r1 = (float)a1, r2 = (float)a2;
    const double g = (type == BM_LP ? (1.0 + r1 + r2) / (1.0 + a1 + a2) : type == BM_BP ? (1.0 - r2) / (1.0 - a2) : 1.0) / a0;
    c->b0[lane] = (float)((type == BM_BP ? al : h / 2.0) * g);
    c->b1[lane] = (float)((type == BM_BP ? 0.0 : type == BM_LP ? h : -h) * g);
    c->b2[lane] = (float)((type == BM_BP ? -al : h / 2.0) * g);
    c->a1[lane] = (float)a1;
    c->a2[lane] = (float)a2;
}

static inline void bm_clear(bandm_t *m)              /* après un relevé */
{
    memset(m->e, 0, sizeof m->e);
    m->frames = 0;
}

static inline void bm_init(bandm_t *m, double fs)
{
    int i;
    memset(m, 0, sizeof *m);
    m->fs = fs;
    m->zone = -1;
    for (i = 0; i < EQ_NG && EQ_GEQ_F[i] <= fs * 0.45; i++)
        bm_design(&m->c[1 + i / 4], i % 4, BM_BP, fs, EQ_GEQ_F[i], EQ_GEQ_Q);
    m->ng = i;
}

/* Zone à mesurer (-1 : aucune) ; en changer efface tout : le niveau de l'une ne passe pas pour celui de l'autre. */
static inline void bm_zone(bandm_t *m, int z)
{
    if (z == m->zone)
        return;
    m->zone = z;
    m->peq = m->geq = 0;
    memset(m->s, 0, sizeof m->s);
    bm_clear(m);
}

/* Quatre filtres de mesure, chacun appliqué deux fois ; énergie de chacun ajoutée à e[0..3]. */
static inline void bm_run4(const bm_coef_t *c, bm_state_t *s, const float *x, int n, double *e)
{
    int i, j;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    const float32x4_t b0 = vld1q_f32(c->b0), b1 = vld1q_f32(c->b1), b2 = vld1q_f32(c->b2);
    const float32x4_t a1 = vld1q_f32(c->a1), a2 = vld1q_f32(c->a2);
    float32x4_t p1 = vld1q_f32(s->p1), p2 = vld1q_f32(s->p2), q1 = vld1q_f32(s->q1), q2 = vld1q_f32(s->q2);
    float32x4_t acc = vdupq_n_f32(0.0f);
    float a[4];
    for (i = 0; i < n; i++) {
        const float32x4_t v = vdupq_n_f32(x[i]);
        const float32x4_t y = vmlaq_f32(p1, b0, v);
        float32x4_t z;
        p1 = vmlsq_f32(vmlaq_f32(p2, b1, v), a1, y);
        p2 = vmlsq_f32(vmulq_f32(b2, v), a2, y);
        z = vmlaq_f32(q1, b0, y);
        q1 = vmlsq_f32(vmlaq_f32(q2, b1, y), a1, z);
        q2 = vmlsq_f32(vmulq_f32(b2, y), a2, z);
        acc = vmlaq_f32(acc, z, z);
    }
    vst1q_f32(s->p1, p1);
    vst1q_f32(s->p2, p2);
    vst1q_f32(s->q1, q1);
    vst1q_f32(s->q2, q2);
    vst1q_f32(a, acc);
    for (j = 0; j < 4; j++)
        e[j] += a[j];
#else
    bm_state_t t = *s;
    float acc[4] = { 0, 0, 0, 0 };
    for (i = 0; i < n; i++) {
        const float v = x[i];
        for (j = 0; j < 4; j++) {                    /* quatre filtres indépendants : calculés ensemble */
            const float y = c->b0[j] * v + t.p1[j], z = c->b0[j] * y + t.q1[j];
            t.p1[j] = c->b1[j] * v - c->a1[j] * y + t.p2[j];
            t.p2[j] = c->b2[j] * v - c->a2[j] * y;
            t.q1[j] = c->b1[j] * y - c->a1[j] * z + t.q2[j];
            t.q2[j] = c->b2[j] * y - c->a2[j] * z;
            acc[j] += z * z;
        }
    }
    *s = t;
    for (j = 0; j < 4; j++)
        e[j] += acc[j];
#endif
}

/* n trames stéréo de la zone mesurée, après ses traitements ; t : réglages de la zone. */
static inline void bm_run(bandm_t *m, const eq_t *t, const int32_t *buf, long n)
{
    float x[BM_BLK];
    long done;
    int i, k;
    m->peq = t->eq_on;
    m->geq = t->geq_on;
    if (!m->peq && !m->geq)
        return;
    for (i = 0; m->peq && i < EQ_NB; i++) {
        const eq_band_t *b = &t->b[i];
        if (m->freq[i] == b->freq && m->shelf[i] == b->shelf)
            continue;
        m->freq[i] = b->freq;
        m->shelf[i] = b->shelf;
        bm_design(&m->c[0], i, !b->shelf ? BM_BP : i == 0 ? BM_LP : BM_HP, m->fs, b->freq, b->shelf ? M_SQRT1_2 : EQ_GEQ_Q);
    }
    for (done = 0; done < n; done += k) {
        k = n - done < BM_BLK ? (int)(n - done) : BM_BLK;
        for (i = 0; i < k; i++)                      /* 1e-18 : évite les nombres dénormalisés */
            x[i] = (float)((0.5 / 2147483648.0) * ((double)buf[2 * (done + i)] + buf[2 * (done + i) + 1])) + 1e-18f;
        if (m->peq)
            bm_run4(&m->c[0], &m->s[0], x, k, m->e[0]);
        for (i = 0; m->geq && i < m->ng; i += 4)
            bm_run4(&m->c[1 + i / 4], &m->s[1 + i / 4], x, k, m->e[1 + i / 4]);
    }
    m->frames += (unsigned long)n;
}

/* Niveau d'une bande depuis le dernier relevé, dBFS : bande i du paramétrique (geq 0) ou du 10 bandes (geq 1). */
static inline double bm_db(const bandm_t *m, int geq, int i)
{
    const double e = geq ? m->e[1 + i / 4][i % 4] : m->e[0][i];
    return m->frames && e > 0.0 ? fmax(BM_FLOOR, 10.0 * log10(e / (double)m->frames)) : BM_FLOOR;
}

/* Champs du relevé : « bands » et « pbands » (null : non mesurés), comme AudioPiTx, et la zone mesurée (0 : aucune). */
static inline int bm_json(const bandm_t *m, char *out, size_t len)
{
    size_t el;
    int g, i, r = snprintf(out, len, "\"bands_zone\":%d", m->zone + 1);
    if (r < 0 || (el = (size_t)r) >= len) return -1;
    for (g = 0; g < 2; g++) {
        const int on = m->zone >= 0 && (g ? m->geq : m->peq);
        r = snprintf(out + el, len - el, ",\"%s\":%s", g ? "bands" : "pbands", on ? "[" : "null");
        if (r < 0 || (el += (size_t)r) >= len) return -1;
        for (i = 0; on && i < (g ? EQ_NG : EQ_NB); i++) {
            r = snprintf(out + el, len - el, "%s%.1f", i ? "," : "", bm_db(m, g, i));
            if (r < 0 || (el += (size_t)r) >= len) return -1;
        }
        if (on) {
            r = snprintf(out + el, len - el, "]");
            if (r < 0 || (el += (size_t)r) >= len) return -1;
        }
    }
    return (int)el;
}

#endif
