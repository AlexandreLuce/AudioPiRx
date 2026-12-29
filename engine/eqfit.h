/*
 * eqfit.h : cloches et plateaux (2e ordre) d'AudioPiRx, communs aux égaliseurs (eq.h) et aux correcteurs de tonalité
 * de la page Mixage (mix.h). Fonctions pures, testées par test_dsp.c.
 */
#ifndef EQFIT_H
#define EQFIT_H

#include <math.h>

#include "dsp.h"

enum { EQ_LOWSHELF, EQ_PEAK, EQ_HIGHSHELF };

/* Filtres du « Audio EQ Cookbook » (R. Bristow-Johnson) ; plateaux réglés par Q (0,71 = pente S 1). */
static inline dsp_coef_t eq_design(int type, double fs, double f, double db, double q)
{
    double A = pow(10.0, db / 40.0), w = 2.0 * M_PI * f / fs, c = cos(w), s = sin(w);
    double b0, b1, b2, a0, a1, a2, al = s / (2.0 * q), sa = 2.0 * sqrt(A) * al;
    if (type == EQ_PEAK) {
        b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A;
        a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A;
    } else if (type == EQ_LOWSHELF) {
        b0 = A * ((A + 1) - (A - 1) * c + sa);
        b1 = 2 * A * ((A - 1) - (A + 1) * c);
        b2 = A * ((A + 1) - (A - 1) * c - sa);
        a0 = (A + 1) + (A - 1) * c + sa;
        a1 = -2 * ((A - 1) + (A + 1) * c);
        a2 = (A + 1) + (A - 1) * c - sa;
    } else {
        b0 = A * ((A + 1) + (A - 1) * c + sa);
        b1 = -2 * A * ((A - 1) + (A + 1) * c);
        b2 = A * ((A + 1) + (A - 1) * c - sa);
        a0 = (A + 1) - (A - 1) * c + sa;
        a1 = 2 * ((A - 1) - (A + 1) * c);
        a2 = (A + 1) - (A - 1) * c - sa;
    }
    return (dsp_coef_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
}

/* |H|² du filtre analogique d'une bande : cloche ou plateau de gain db = 40 log10(A) à x fois sa fréquence. */
static inline double eq_h2(int type, double A, double q, double x)
{
    const double x2 = x * x;
    double e, n, m;
    if (type == EQ_PEAK) {
        e = (1 - x2) * (1 - x2);
        return (e + x2 * A * A / (q * q)) / (e + x2 / (A * A * q * q));
    }
    e = A * x2 / (q * q);
    n = (A - x2) * (A - x2) + e;                     /* plateau grave ; aigu : les deux facteurs échangés */
    m = (1 - A * x2) * (1 - A * x2) + e;
    return type == EQ_LOWSHELF ? A * A * n / m : A * A * m / n;
}

#define EQ_FIT      8                   /* fréquences d'ajustement */
#define EQ_FIT_MIN  (1.0 / 500.0)       /* f / fs en dessous de quoi la transformation bilinéaire suffit (< 0,01 dB) */

/* Cloches et plateaux des égaliseurs, au plus près de leur courbe analogique jusqu'à 20 kHz. La transformation
 * bilinéaire de eq_design écrase les aigus contre fs/2 : cloche de 12 dB à 16 kHz, plusieurs dB de moins que prévu à
 * 20 kHz en 48 kHz. Ici (méthode de M. Vicanek, « Matched Second Order Digital Filters ») : pôles du filtre
 * analogique, exacts, et numérateur ajusté sur |H|² (moindres carrés, exact en continu). Le filtre calculé est celui
 * des deux sens (renforcer, atténuer) dont les pôles sont les plus bas ; l'autre est son inverse exact : +6 dB puis
 * -6 dB s'annulent. */
static inline dsp_coef_t eq_design_m(int type, double fs, double f, double db, double q)
{
    const int up = type == EQ_HIGHSHELF ? db < 0 : db > 0;   /* sens calculé ; sinon : son inverse */
    const double A = pow(10.0, (type == EQ_HIGHSHELF ? -fabs(db) : fabs(db)) / 40.0), w0 = 2.0 * M_PI * f / fs;
    const double top = fmin(20000.0, 0.49 * fs), lo = fmin(f, top) / 8.0, step = pow(top / lo, 1.0 / (EQ_FIT - 1));
    double wp, d, e, a1, a2, A0, A1, A2, s11 = 0, s12 = 0, s22 = 0, t1 = 0, t2 = 0, det, B1, B2, w, z, b0, b1, b2, h = lo;
    int i;

    if (db == 0.0 || f < EQ_FIT_MIN * fs)            /* 0 dB : neutre (numérateur = dénominateur) */
        return eq_design(type, fs, f, db, q);
    wp = type == EQ_PEAK ? w0 : type == EQ_LOWSHELF ? w0 / sqrt(A) : w0 * sqrt(A);   /* pôles : fréquence, amortissement */
    d = 1.0 / (2.0 * (type == EQ_PEAK ? q * A : q));
    e = exp(-d * wp);
    a1 = -2.0 * e * (d <= 1.0 ? cos(sqrt(1.0 - d * d) * wp) : cosh(sqrt(d * d - 1.0) * wp));
    a2 = e * e;
    /* |A|² et |B|² sur la base 1 - u, u = sin²(w/2), v = 4 u (1 - u) */
    A0 = (1 + a1 + a2) * (1 + a1 + a2);
    A1 = (1 - a1 + a2) * (1 - a1 + a2);
    A2 = -4.0 * a2;
    z = eq_h2(type, A, q, 0.0) * A0;                 /* |B|² en continu, exact */
    for (i = 0; i < EQ_FIT; i++, h *= step) {
        double u = sin(M_PI * h / fs), v, t, r;
        u *= u;
        v = 4.0 * u * (1.0 - u);
        t = eq_h2(type, A, q, h / f) * (A0 * (1.0 - u) + A1 * u + A2 * v);       /* |B|² voulu */
        r = (t - z * (1.0 - u)) / t;
        u /= t;
        v /= t;
        s11 += u * u; s12 += u * v; s22 += v * v; t1 += u * r; t2 += v * r;
    }
    det = s11 * s22 - s12 * s12;
    B1 = (t1 * s22 - t2 * s12) / det;
    B2 = (t2 * s11 - t1 * s12) / det;
    w = 0.5 * (sqrt(z) + sqrt(fmax(0.0, B1)));
    if (!(B1 >= 0.0) || !(w * w + B2 > 0.0))         /* pas de numérateur réel : filtre d'origine */
        return eq_design(type, fs, f, db, q);
    b0 = 0.5 * (w + sqrt(w * w + B2));
    b1 = 0.5 * (sqrt(z) - sqrt(B1));
    b2 = -B2 / (4.0 * b0);
    if (up)
        return (dsp_coef_t){ b0, b1, b2, a1, a2 };
    if (!(fabs(b2 / b0) < 1.0) || !(fabs(b1 / b0) < 1.0 + b2 / b0))      /* inverse instable : idem */
        return eq_design(type, fs, f, db, q);
    return (dsp_coef_t){ 1.0 / b0, a1 / b0, a2 / b0, b1 / b0, b2 / b0 };
}

#endif
