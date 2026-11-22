// SPDX-License-Identifier: GPL-3.0-or-later
// SGP4 / SDP4. See sgp4.h for the source note. Variable names follow the published equations (Spacetrack Report #3).
#include "sgp4.h"
#include <cmath>

namespace zeesdr::orbit {

namespace {

// WGS-72 (the constants the model is defined with)
constexpr double kMu = 398600.8;              // km^3/s^2
constexpr double kRe = 6378.135;              // km
const double kXke = 60.0 / std::sqrt(kRe * kRe * kRe / kMu);  // per minute (Earth radii^1.5)
constexpr double kJ2 = 0.001082616;
constexpr double kJ3 = -0.00000253881;
constexpr double kJ4 = -0.00000165597;
constexpr double kJ3oJ2 = kJ3 / kJ2;
constexpr double kX2o3 = 2.0 / 3.0;
constexpr double kTemp4 = 1.5e-12;
constexpr double kRptim = 4.37526908801129966e-3;  // Earth rotation, rad/min

// Lunar-solar constants of the deep-space terms
constexpr double kZns = 1.19459e-5, kZes = 0.01675, kZnl = 1.5835218e-4, kZel = 0.05490;

inline double wrap2pi(double x) { return std::fmod(x, kTwoPi); }

// Sidereal time at the epoch: the current GMST expression of the improved model.
double siderealAtEpoch(double epochDays) { return gmstRad(epochDays + 2433281.5); }

// Lunar-solar periodic corrections (long period and secular-to-periodic terms) for deep space. init = true only for
// the epoch call, which this implementation does not need (the epoch periodics are not subtracted).
void dpper(const Satellite& s, double t, double& ep, double& inclp, double& nodep, double& argpp, double& mp) {
    double zm = s.zmos + kZns * t;
    double zf = zm + 2.0 * kZes * std::sin(zm);
    double sinzf = std::sin(zf);
    double f2 = 0.5 * sinzf * sinzf - 0.25;
    double f3 = -0.5 * sinzf * std::cos(zf);
    const double ses = s.se2 * f2 + s.se3 * f3;
    const double sis = s.si2 * f2 + s.si3 * f3;
    const double sls = s.sl2 * f2 + s.sl3 * f3 + s.sl4 * sinzf;
    const double sghs = s.sgh2 * f2 + s.sgh3 * f3 + s.sgh4 * sinzf;
    const double shs = s.sh2 * f2 + s.sh3 * f3;
    zm = s.zmol + kZnl * t;
    zf = zm + 2.0 * kZel * std::sin(zm);
    sinzf = std::sin(zf);
    f2 = 0.5 * sinzf * sinzf - 0.25;
    f3 = -0.5 * sinzf * std::cos(zf);
    const double sel = s.ee2 * f2 + s.e3 * f3;
    const double sil = s.xi2 * f2 + s.xi3 * f3;
    const double sll = s.xl2 * f2 + s.xl3 * f3 + s.xl4 * sinzf;
    const double sghl = s.xgh2 * f2 + s.xgh3 * f3 + s.xgh4 * sinzf;
    const double shll = s.xh2 * f2 + s.xh3 * f3;
    const double pe = ses + sel;
    const double pinc = sis + sil;
    const double pl = sls + sll;
    double pgh = sghs + sghl;
    double ph = shs + shll;

    inclp += pinc;
    ep += pe;
    const double sinip = std::sin(inclp);
    const double cosip = std::cos(inclp);
    if (inclp >= 0.2) {
        // apply periodics directly
        ph /= sinip;
        pgh -= cosip * ph;
        argpp += pgh;
        nodep += ph;
        mp += pl;
    }
    else {
        // apply periodics with the Lyddane modification
        const double sinop = std::sin(nodep);
        const double cosop = std::cos(nodep);
        double alfdp = sinip * sinop;
        double betdp = sinip * cosop;
        const double dalf = ph * cosop + pinc * cosip * sinop;
        const double dbet = -ph * sinop + pinc * cosip * cosop;
        alfdp += dalf;
        betdp += dbet;
        nodep = std::fmod(nodep, kTwoPi);
        double xls = mp + argpp + cosip * nodep;
        const double dls = pl + pgh - pinc * nodep * sinip;
        xls += dls;
        const double xnoh = nodep;
        nodep = std::atan2(alfdp, betdp);
        if (std::fabs(xnoh - nodep) > kPi) {
            if (nodep < xnoh) nodep += kTwoPi;
            else nodep -= kTwoPi;
        }
        mp += pl;
        argpp = xls - mp - cosip * nodep;
    }
}

// Deep-space secular and resonance effects at time t (minutes). The resonance integrator always restarts from the epoch,
// which gives the same numbers as stepping on from a saved state (the steps are fixed 720-minute multiples).
void dspace(const Satellite& s, double t, double& em, double& argpm, double& inclm, double& mm, double& nodem, double& nm) {
    constexpr double fasx2 = 0.13130908, fasx4 = 2.8843198, fasx6 = 0.37448087;
    constexpr double g22 = 5.7686396, g32 = 0.95240898, g44 = 1.8014998, g52 = 1.0508330, g54 = 4.4108898;
    constexpr double stepp = 720.0, stepn = -720.0, step2 = 259200.0;

    const double theta = std::fmod(s.gsto + t * kRptim, kTwoPi);
    em += s.dedt * t;
    inclm += s.didt * t;
    argpm += s.domdt * t;
    nodem += s.dnodt * t;
    mm += s.dmdt * t;

    double ft = 0.0;
    if (s.irez != 0) {
        double atime = 0.0, xni = s.no, xli = s.xlamo;
        const double delt = t > 0.0 ? stepp : stepn;
        double xndt = 0, xnddt = 0, xldot = 0;
        for (int guard = 0; guard < 100000; guard++) {
            if (s.irez != 2) {
                // near-synchronous resonance terms
                xndt = s.del1 * std::sin(xli - fasx2) + s.del2 * std::sin(2.0 * (xli - fasx4)) + s.del3 * std::sin(3.0 * (xli - fasx6));
                xldot = xni + s.xfact;
                xnddt = s.del1 * std::cos(xli - fasx2) + 2.0 * s.del2 * std::cos(2.0 * (xli - fasx4)) +
                        3.0 * s.del3 * std::cos(3.0 * (xli - fasx6));
                xnddt *= xldot;
            }
            else {
                // half-day resonance terms
                const double xomi = s.argpo + s.argpdot * atime;
                const double x2omi = xomi + xomi;
                const double x2li = xli + xli;
                xndt = s.d2201 * std::sin(x2omi + xli - g22) + s.d2211 * std::sin(xli - g22) + s.d3210 * std::sin(xomi + xli - g32) +
                       s.d3222 * std::sin(-xomi + xli - g32) + s.d4410 * std::sin(x2omi + x2li - g44) + s.d4422 * std::sin(x2li - g44) +
                       s.d5220 * std::sin(xomi + xli - g52) + s.d5232 * std::sin(-xomi + xli - g52) + s.d5421 * std::sin(xomi + x2li - g54) +
                       s.d5433 * std::sin(-xomi + x2li - g54);
                xldot = xni + s.xfact;
                xnddt = s.d2201 * std::cos(x2omi + xli - g22) + s.d2211 * std::cos(xli - g22) + s.d3210 * std::cos(xomi + xli - g32) +
                        s.d3222 * std::cos(-xomi + xli - g32) + s.d5220 * std::cos(xomi + xli - g52) + s.d5232 * std::cos(-xomi + xli - g52) +
                        2.0 * (s.d4410 * std::cos(x2omi + x2li - g44) + s.d4422 * std::cos(x2li - g44) + s.d5421 * std::cos(xomi + x2li - g54) +
                               s.d5433 * std::cos(-xomi + x2li - g54));
                xnddt *= xldot;
            }
            if (std::fabs(t - atime) >= stepp) {
                xli += xldot * delt + xndt * step2;
                xni += xndt * delt + xnddt * step2;
                atime += delt;
            }
            else {
                ft = t - atime;
                break;
            }
        }
        nm = xni + xndt * ft + xnddt * ft * ft * 0.5;
        const double xl = xli + xldot * ft + xndt * ft * ft * 0.5;
        if (s.irez != 1) mm = xl - 2.0 * nodem + 2.0 * theta;
        else mm = xl - nodem - argpm + theta;
    }
}

// Temporaries shared by the deep-space initialisation (the "common" terms of the lunar-solar model and the resonance setup)
struct DeepInit {
    double s1, s2, s3, s4, s5;
    double ss1, ss2, ss3, ss4, ss5;
    double sz1, sz3, sz11, sz13, sz21, sz23, sz31, sz33;
    double z1, z3, z11, z13, z21, z23, z31, z33;
    double snodm, cnodm, sinim, cosim, emsq, nm, em;
};

void dscom(Satellite& s, DeepInit& d) {
    constexpr double c1ss = 2.9864797e-6, c1l = 4.7968065e-7;
    constexpr double zsinis = 0.39785416, zcosis = 0.91744867, zcosgs = 0.1945905, zsings = -0.98088458;

    d.nm = s.no;
    d.em = s.ecco;
    d.snodm = std::sin(s.nodeo);
    d.cnodm = std::cos(s.nodeo);
    const double sinomm = std::sin(s.argpo);
    const double cosomm = std::cos(s.argpo);
    d.sinim = std::sin(s.inclo);
    d.cosim = std::cos(s.inclo);
    d.emsq = d.em * d.em;
    const double betasq = 1.0 - d.emsq;
    const double rtemsq = std::sqrt(betasq);

    const double day = s.epochDays + 18261.5;  // tc = 0 at initialisation
    const double xnodce = std::fmod(4.5236020 - 9.2422029e-4 * day, kTwoPi);
    const double stem = std::sin(xnodce);
    const double ctem = std::cos(xnodce);
    const double zcosil = 0.91375164 - 0.03568096 * ctem;
    const double zsinil = std::sqrt(1.0 - zcosil * zcosil);
    const double zsinhl = 0.089683511 * stem / zsinil;
    const double zcoshl = std::sqrt(1.0 - zsinhl * zsinhl);
    const double gam = 5.8351514 + 0.0019443680 * day;
    double zx = 0.39785416 * stem / zsinil;
    const double zy = zcoshl * ctem + 0.91744867 * zsinhl * stem;
    zx = std::atan2(zx, zy);
    zx = gam + zx - xnodce;
    const double zcosgl = std::cos(zx);
    const double zsingl = std::sin(zx);

    double zcosg = zcosgs, zsing = zsings, zcosi = zcosis, zsini = zsinis, zcosh = d.cnodm, zsinh = d.snodm, cc = c1ss;
    const double xnoi = 1.0 / d.nm;
    double z1 = 0, z2 = 0, z3 = 0, z11 = 0, z12 = 0, z13 = 0, z21 = 0, z22 = 0, z23 = 0, z31 = 0, z32 = 0, z33 = 0;
    double s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0, s6 = 0, s7 = 0;
    double ss1 = 0, ss2 = 0, ss3 = 0, ss4 = 0, ss5 = 0, ss6 = 0, ss7 = 0;
    double sz1 = 0, sz2 = 0, sz3 = 0, sz11 = 0, sz12 = 0, sz13 = 0, sz21 = 0, sz22 = 0, sz23 = 0, sz31 = 0, sz32 = 0, sz33 = 0;
    for (int lsflg = 1; lsflg <= 2; ++lsflg) {
        const double a1 = zcosg * zcosh + zsing * zcosi * zsinh;
        const double a3 = -zsing * zcosh + zcosg * zcosi * zsinh;
        const double a7 = -zcosg * zsinh + zsing * zcosi * zcosh;
        const double a8 = zsing * zsini;
        const double a9 = zsing * zsinh + zcosg * zcosi * zcosh;
        const double a10 = zcosg * zsini;
        const double a2 = d.cosim * a7 + d.sinim * a8;
        const double a4 = d.cosim * a9 + d.sinim * a10;
        const double a5 = -d.sinim * a7 + d.cosim * a8;
        const double a6 = -d.sinim * a9 + d.cosim * a10;
        const double x1 = a1 * cosomm + a2 * sinomm;
        const double x2 = a3 * cosomm + a4 * sinomm;
        const double x3 = -a1 * sinomm + a2 * cosomm;
        const double x4 = -a3 * sinomm + a4 * cosomm;
        const double x5 = a5 * sinomm;
        const double x6 = a6 * sinomm;
        const double x7 = a5 * cosomm;
        const double x8 = a6 * cosomm;
        z31 = 12.0 * x1 * x1 - 3.0 * x3 * x3;
        z32 = 24.0 * x1 * x2 - 6.0 * x3 * x4;
        z33 = 12.0 * x2 * x2 - 3.0 * x4 * x4;
        z1 = 3.0 * (a1 * a1 + a2 * a2) + z31 * d.emsq;
        z2 = 6.0 * (a1 * a3 + a2 * a4) + z32 * d.emsq;
        z3 = 3.0 * (a3 * a3 + a4 * a4) + z33 * d.emsq;
        z11 = -6.0 * a1 * a5 + d.emsq * (-24.0 * x1 * x7 - 6.0 * x3 * x5);
        z12 = -6.0 * (a1 * a6 + a3 * a5) + d.emsq * (-24.0 * (x2 * x7 + x1 * x8) - 6.0 * (x3 * x6 + x4 * x5));
        z13 = -6.0 * a3 * a6 + d.emsq * (-24.0 * x2 * x8 - 6.0 * x4 * x6);
        z21 = 6.0 * a2 * a5 + d.emsq * (24.0 * x1 * x5 - 6.0 * x3 * x7);
        z22 = 6.0 * (a4 * a5 + a2 * a6) + d.emsq * (24.0 * (x2 * x5 + x1 * x6) - 6.0 * (x4 * x7 + x3 * x8));
        z23 = 6.0 * a4 * a6 + d.emsq * (24.0 * x2 * x6 - 6.0 * x4 * x8);
        z1 = z1 + z1 + betasq * z31;
        z2 = z2 + z2 + betasq * z32;
        z3 = z3 + z3 + betasq * z33;
        s3 = cc * xnoi;
        s2 = -0.5 * s3 / rtemsq;
        s4 = s3 * rtemsq;
        s1 = -15.0 * d.em * s4;
        s5 = x1 * x3 + x2 * x4;
        s6 = x2 * x3 + x1 * x4;
        s7 = x2 * x4 - x1 * x3;
        if (lsflg == 1) {  // solar terms kept, now the lunar terms
            ss1 = s1; ss2 = s2; ss3 = s3; ss4 = s4; ss5 = s5; ss6 = s6; ss7 = s7;
            sz1 = z1; sz2 = z2; sz3 = z3; sz11 = z11; sz12 = z12; sz13 = z13;
            sz21 = z21; sz22 = z22; sz23 = z23; sz31 = z31; sz32 = z32; sz33 = z33;
            zcosg = zcosgl;
            zsing = zsingl;
            zcosi = zcosil;
            zsini = zsinil;
            zcosh = d.cnodm * zcoshl + d.snodm * zsinhl;
            zsinh = d.snodm * zcoshl - d.cnodm * zsinhl;
            cc = c1l;
        }
    }
    s.zmol = std::fmod(4.7199672 + 0.22997150 * day - gam, kTwoPi);
    s.zmos = std::fmod(6.2565837 + 0.017201977 * day, kTwoPi);
    // solar terms
    s.se2 = 2.0 * ss1 * ss6;
    s.se3 = 2.0 * ss1 * ss7;
    s.si2 = 2.0 * ss2 * sz12;
    s.si3 = 2.0 * ss2 * (sz13 - sz11);
    s.sl2 = -2.0 * ss3 * sz2;
    s.sl3 = -2.0 * ss3 * (sz3 - sz1);
    s.sl4 = -2.0 * ss3 * (-21.0 - 9.0 * d.emsq) * kZes;
    s.sgh2 = 2.0 * ss4 * sz32;
    s.sgh3 = 2.0 * ss4 * (sz33 - sz31);
    s.sgh4 = -18.0 * ss4 * kZes;
    s.sh2 = -2.0 * ss2 * sz22;
    s.sh3 = -2.0 * ss2 * (sz23 - sz21);
    // lunar terms
    s.ee2 = 2.0 * s1 * s6;
    s.e3 = 2.0 * s1 * s7;
    s.xi2 = 2.0 * s2 * z12;
    s.xi3 = 2.0 * s2 * (z13 - z11);
    s.xl2 = -2.0 * s3 * z2;
    s.xl3 = -2.0 * s3 * (z3 - z1);
    s.xl4 = -2.0 * s3 * (-21.0 - 9.0 * d.emsq) * kZel;
    s.xgh2 = 2.0 * s4 * z32;
    s.xgh3 = 2.0 * s4 * (z33 - z31);
    s.xgh4 = -18.0 * s4 * kZel;
    s.xh2 = -2.0 * s2 * z22;
    s.xh3 = -2.0 * s2 * (z23 - z21);

    d.s1 = s1; d.s2 = s2; d.s3 = s3; d.s4 = s4; d.s5 = s5;
    d.ss1 = ss1; d.ss2 = ss2; d.ss3 = ss3; d.ss4 = ss4; d.ss5 = ss5;
    d.sz1 = sz1; d.sz3 = sz3; d.sz11 = sz11; d.sz13 = sz13; d.sz21 = sz21; d.sz23 = sz23; d.sz31 = sz31; d.sz33 = sz33;
    d.z1 = z1; d.z3 = z3; d.z11 = z11; d.z13 = z13; d.z21 = z21; d.z23 = z23; d.z31 = z31; d.z33 = z33;
}

// Secular rates of the lunar-solar terms and the resonance set-up (12-hour and 24-hour orbits)
void dsinit(Satellite& s, const DeepInit& d) {
    constexpr double q22 = 1.7891679e-6, q31 = 2.1460748e-6, q33 = 2.2123015e-7;
    constexpr double root22 = 1.7891679e-6, root44 = 7.3636953e-9, root54 = 2.1765803e-9;
    constexpr double root32 = 3.7393792e-7, root52 = 1.1428639e-7;

    const double nm = d.nm;
    double em = d.em, emsq = d.emsq;
    const double inclm = s.inclo;
    s.irez = 0;
    if (nm < 0.0052359877 && nm > 0.0034906585) s.irez = 1;
    if (nm >= 8.26e-3 && nm <= 9.24e-3 && em >= 0.5) s.irez = 2;

    // solar terms
    const double ses = d.ss1 * kZns * d.ss5;
    const double sis = d.ss2 * kZns * (d.sz11 + d.sz13);
    const double sls = -kZns * d.ss3 * (d.sz1 + d.sz3 - 14.0 - 6.0 * emsq);
    const double sghs = d.ss4 * kZns * (d.sz31 + d.sz33 - 6.0);
    double shs = -kZns * d.ss2 * (d.sz21 + d.sz23);
    const bool lowIncl = inclm < 5.2359877e-2 || inclm > kPi - 5.2359877e-2;
    if (lowIncl) shs = 0.0;
    if (d.sinim != 0.0) shs = shs / d.sinim;
    const double sgs = sghs - d.cosim * shs;
    // lunar terms
    s.dedt = ses + d.s1 * kZnl * d.s5;
    s.didt = sis + d.s2 * kZnl * (d.z11 + d.z13);
    s.dmdt = sls - kZnl * d.s3 * (d.z1 + d.z3 - 14.0 - 6.0 * emsq);
    const double sghl = d.s4 * kZnl * (d.z31 + d.z33 - 6.0);
    double shll = -kZnl * d.s2 * (d.z21 + d.z23);
    if (lowIncl) shll = 0.0;
    s.domdt = sgs + sghl;
    s.dnodt = shs;
    if (d.sinim != 0.0) {
        s.domdt -= d.cosim / d.sinim * shll;
        s.dnodt += shll / d.sinim;
    }

    if (s.irez != 0) {
        const double theta = std::fmod(s.gsto, kTwoPi);  // tc = 0
        const double aonv = std::pow(nm / kXke, kX2o3);
        if (s.irez == 2) {
            // geopotential resonance for 12-hour orbits
            const double cosisq = d.cosim * d.cosim;
            const double emo = em;
            const double emsqo = emsq;
            em = s.ecco;
            emsq = s.ecco * s.ecco;
            const double eoc = em * emsq;
            const double g201 = -0.306 - (em - 0.64) * 0.440;
            double g211, g310, g322, g410, g422, g520, g533, g521, g532;
            if (em <= 0.65) {
                g211 = 3.616 - 13.2470 * em + 16.2900 * emsq;
                g310 = -19.302 + 117.3900 * em - 228.4190 * emsq + 156.5910 * eoc;
                g322 = -18.9068 + 109.7927 * em - 214.6334 * emsq + 146.5816 * eoc;
                g410 = -41.122 + 242.6940 * em - 471.0940 * emsq + 313.9530 * eoc;
                g422 = -146.407 + 841.8800 * em - 1629.014 * emsq + 1083.4350 * eoc;
                g520 = -532.114 + 3017.977 * em - 5740.032 * emsq + 3708.2760 * eoc;
            }
            else {
                g211 = -72.099 + 331.819 * em - 508.738 * emsq + 266.724 * eoc;
                g310 = -346.844 + 1582.851 * em - 2415.925 * emsq + 1246.113 * eoc;
                g322 = -342.585 + 1554.908 * em - 2366.899 * emsq + 1215.972 * eoc;
                g410 = -1052.797 + 4758.686 * em - 7193.992 * emsq + 3651.957 * eoc;
                g422 = -3581.690 + 16178.110 * em - 24462.770 * emsq + 12422.520 * eoc;
                if (em > 0.715) g520 = -5149.66 + 29936.92 * em - 54087.36 * emsq + 31324.56 * eoc;
                else g520 = 1464.74 - 4664.75 * em + 3763.64 * emsq;
            }
            if (em < 0.7) {
                g533 = -919.22770 + 4988.6100 * em - 9064.7700 * emsq + 5542.21 * eoc;
                g521 = -822.71072 + 4568.6173 * em - 8491.4146 * emsq + 5337.524 * eoc;
                g532 = -853.66600 + 4690.2500 * em - 8624.7700 * emsq + 5341.4 * eoc;
            }
            else {
                g533 = -37995.780 + 161616.52 * em - 229838.20 * emsq + 109377.94 * eoc;
                g521 = -51752.104 + 218913.95 * em - 309468.16 * emsq + 146349.42 * eoc;
                g532 = -40023.880 + 170470.89 * em - 242699.48 * emsq + 115605.82 * eoc;
            }
            const double sini2 = d.sinim * d.sinim;
            const double f220 = 0.75 * (1.0 + 2.0 * d.cosim + cosisq);
            const double f221 = 1.5 * sini2;
            const double f321 = 1.875 * d.sinim * (1.0 - 2.0 * d.cosim - 3.0 * cosisq);
            const double f322 = -1.875 * d.sinim * (1.0 + 2.0 * d.cosim - 3.0 * cosisq);
            const double f441 = 35.0 * sini2 * f220;
            const double f442 = 39.3750 * sini2 * sini2;
            const double f522 = 9.84375 * d.sinim * (sini2 * (1.0 - 2.0 * d.cosim - 5.0 * cosisq) + 0.33333333 * (-2.0 + 4.0 * d.cosim + 6.0 * cosisq));
            const double f523 = d.sinim * (4.92187512 * sini2 * (-2.0 - 4.0 * d.cosim + 10.0 * cosisq) + 6.56250012 * (1.0 + 2.0 * d.cosim - 3.0 * cosisq));
            const double f542 = 29.53125 * d.sinim * (2.0 - 8.0 * d.cosim + cosisq * (-12.0 + 8.0 * d.cosim + 10.0 * cosisq));
            const double f543 = 29.53125 * d.sinim * (-2.0 - 8.0 * d.cosim + cosisq * (12.0 + 8.0 * d.cosim - 10.0 * cosisq));
            const double xno2 = nm * nm;
            const double ainv2 = aonv * aonv;
            double temp1 = 3.0 * xno2 * ainv2;
            double temp = temp1 * root22;
            s.d2201 = temp * f220 * g201;
            s.d2211 = temp * f221 * g211;
            temp1 = temp1 * aonv;
            temp = temp1 * root32;
            s.d3210 = temp * f321 * g310;
            s.d3222 = temp * f322 * g322;
            temp1 = temp1 * aonv;
            temp = 2.0 * temp1 * root44;
            s.d4410 = temp * f441 * g410;
            s.d4422 = temp * f442 * g422;
            temp1 = temp1 * aonv;
            temp = temp1 * root52;
            s.d5220 = temp * f522 * g520;
            s.d5232 = temp * f523 * g532;
            temp = 2.0 * temp1 * root54;
            s.d5421 = temp * f542 * g521;
            s.d5433 = temp * f543 * g533;
            s.xlamo = std::fmod(s.mo + s.nodeo + s.nodeo - theta - theta, kTwoPi);
            s.xfact = s.mdot + s.dmdt + 2.0 * (s.nodedot + s.dnodt - kRptim) - s.no;
            em = emo;
            emsq = emsqo;
        }
        if (s.irez == 1) {
            // geopotential resonance for 24-hour orbits
            const double g200 = 1.0 + emsq * (-2.5 + 0.8125 * emsq);
            const double g310 = 1.0 + 2.0 * emsq;
            const double g300 = 1.0 + emsq * (-6.0 + 6.60937 * emsq);
            const double f220 = 0.75 * (1.0 + d.cosim) * (1.0 + d.cosim);
            const double f311 = 0.9375 * d.sinim * d.sinim * (1.0 + 3.0 * d.cosim) - 0.75 * (1.0 + d.cosim);
            double f330 = 1.0 + d.cosim;
            f330 = 1.875 * f330 * f330 * f330;
            s.del1 = 3.0 * nm * nm * aonv * aonv;
            s.del2 = 2.0 * s.del1 * f220 * g200 * q22;
            s.del3 = 3.0 * s.del1 * f330 * g300 * q33 * aonv;
            s.del1 = s.del1 * f311 * g310 * q31 * aonv;
            s.xlamo = std::fmod(s.mo + s.nodeo + s.argpo - theta, kTwoPi);
            s.xfact = s.mdot + (s.argpdot + s.nodedot) - kRptim + s.dmdt + s.domdt + s.dnodt - s.no;
        }
    }
}

}  // namespace

const char* sgpStatusText(SgpStatus s) {
    switch (s) {
        case SgpStatus::Ok: return "ok";
        case SgpStatus::EccentricityRange: return "the mean eccentricity is out of range";
        case SgpStatus::MeanMotionNotPositive: return "the mean motion is not positive";
        case SgpStatus::PerturbedEccentricity: return "the perturbed eccentricity is out of range";
        case SgpStatus::SemiLatusRectumNegative: return "the semi-latus rectum is negative";
        case SgpStatus::SubOrbital: return "the orbit is sub-orbital";
        case SgpStatus::Decayed: return "the satellite has decayed";
        case SgpStatus::TimeOutOfRange: return "the time is too far from the orbit's epoch";
        case SgpStatus::NotFinite: return "the calculation did not give a usable number";
        case SgpStatus::NotInitialised: return "the orbit was not initialised";
    }
    return "unknown";
}

bool sgp4InitElements(Satellite& s, int32_t catalogNumber, const JulianDate& epoch, double bstar, double ecco, double argpo, double inclo,
                      double mo, double noKozai, double nodeo) {
    s = Satellite();
    s.catalogNumber = catalogNumber;
    s.jdEpochWhole = epoch.whole;
    s.jdEpochFrac = epoch.frac;
    s.epochDays = (epoch.whole - 2433281.5) + epoch.frac;
    s.bstar = bstar;
    s.ecco = ecco;
    s.argpo = argpo;
    s.inclo = inclo;
    s.mo = mo;
    s.nodeo = nodeo;
    s.no = noKozai;
    if (!std::isfinite(bstar) || !std::isfinite(ecco) || !std::isfinite(argpo) || !std::isfinite(inclo) || !std::isfinite(mo) ||
        !std::isfinite(noKozai) || !std::isfinite(nodeo) || !std::isfinite(s.epochDays)) {
        s.initStatus = SgpStatus::NotFinite;
        return false;
    }
    if (ecco < 0.0 || ecco >= 1.0) {
        s.initStatus = SgpStatus::EccentricityRange;
        return false;
    }
    if (noKozai <= 0.0) {
        s.initStatus = SgpStatus::MeanMotionNotPositive;
        return false;
    }

    // ---- initl: recover the Brouwer mean motion and the geometry terms ----
    const double eccsq = ecco * ecco;
    const double omeosq = 1.0 - eccsq;
    const double rteosq = std::sqrt(omeosq);
    const double cosio = std::cos(inclo);
    const double cosio2 = cosio * cosio;
    const double ak = std::pow(kXke / s.no, kX2o3);
    const double d1 = 0.75 * kJ2 * (3.0 * cosio2 - 1.0) / (rteosq * omeosq);
    double del = d1 / (ak * ak);
    const double adel = ak * (1.0 - del * del - del * (1.0 / 3.0 + 134.0 * del * del / 81.0));
    del = d1 / (adel * adel);
    s.no = s.no / (1.0 + del);
    const double ao = std::pow(kXke / s.no, kX2o3);
    const double sinio = std::sin(inclo);
    const double po = ao * omeosq;
    const double con42 = 1.0 - 5.0 * cosio2;
    s.con41 = -con42 - cosio2 - cosio2;
    const double posq = po * po;
    const double rp = ao * (1.0 - ecco);
    s.gsto = siderealAtEpoch(s.epochDays);
    s.periodMin = kTwoPi / s.no;

    // ---- sgp4init ----
    const double ss = 78.0 / kRe + 1.0;
    const double qzms2ttemp = (120.0 - 78.0) / kRe;
    const double qzms2t = qzms2ttemp * qzms2ttemp * qzms2ttemp * qzms2ttemp;
    s.isimp = rp < (220.0 / kRe + 1.0);
    double sfour = ss;
    double qzms24 = qzms2t;
    const double perige = (rp - 1.0) * kRe;
    if (perige < 156.0) {
        sfour = perige - 78.0;
        if (perige < 98.0) sfour = 20.0;
        const double qzms24temp = (120.0 - sfour) / kRe;
        qzms24 = qzms24temp * qzms24temp * qzms24temp * qzms24temp;
        sfour = sfour / kRe + 1.0;
    }
    const double pinvsq = 1.0 / posq;
    const double tsi = 1.0 / (ao - sfour);
    s.eta = ao * ecco * tsi;
    const double etasq = s.eta * s.eta;
    const double eeta = ecco * s.eta;
    const double psisq = std::fabs(1.0 - etasq);
    const double coef = qzms24 * std::pow(tsi, 4.0);
    const double coef1 = coef / std::pow(psisq, 3.5);
    const double cc2 = coef1 * s.no *
                       (ao * (1.0 + 1.5 * etasq + eeta * (4.0 + etasq)) +
                        0.375 * kJ2 * tsi / psisq * s.con41 * (8.0 + 3.0 * etasq * (8.0 + etasq)));
    s.cc1 = bstar * cc2;
    double cc3 = 0.0;
    if (ecco > 1.0e-4) cc3 = -2.0 * coef * tsi * kJ3oJ2 * s.no * sinio / ecco;
    s.x1mth2 = 1.0 - cosio2;
    s.cc4 = 2.0 * s.no * coef1 * ao * omeosq *
            (s.eta * (2.0 + 0.5 * etasq) + ecco * (0.5 + 2.0 * etasq) -
             kJ2 * tsi / (ao * psisq) *
                 (-3.0 * s.con41 * (1.0 - 2.0 * eeta + etasq * (1.5 - 0.5 * eeta)) +
                  0.75 * s.x1mth2 * (2.0 * etasq - eeta * (1.0 + etasq)) * std::cos(2.0 * argpo)));
    s.cc5 = 2.0 * coef1 * ao * omeosq * (1.0 + 2.75 * (etasq + eeta) + eeta * etasq);
    const double cosio4 = cosio2 * cosio2;
    const double temp1 = 1.5 * kJ2 * pinvsq * s.no;
    const double temp2 = 0.5 * temp1 * kJ2 * pinvsq;
    const double temp3 = -0.46875 * kJ4 * pinvsq * pinvsq * s.no;
    s.mdot = s.no + 0.5 * temp1 * rteosq * s.con41 + 0.0625 * temp2 * rteosq * (13.0 - 78.0 * cosio2 + 137.0 * cosio4);
    s.argpdot = -0.5 * temp1 * con42 + 0.0625 * temp2 * (7.0 - 114.0 * cosio2 + 395.0 * cosio4) +
                temp3 * (3.0 - 36.0 * cosio2 + 49.0 * cosio4);
    const double xhdot1 = -temp1 * cosio;
    s.nodedot = xhdot1 + (0.5 * temp2 * (4.0 - 19.0 * cosio2) + 2.0 * temp3 * (3.0 - 7.0 * cosio2)) * cosio;
    s.omgcof = bstar * cc3 * std::cos(argpo);
    s.xmcof = 0.0;
    if (ecco > 1.0e-4) s.xmcof = -kX2o3 * coef * bstar / eeta;
    s.nodecf = 3.5 * omeosq * xhdot1 * s.cc1;
    s.t2cof = 1.5 * s.cc1;
    if (std::fabs(cosio + 1.0) > 1.5e-12) s.xlcof = -0.25 * kJ3oJ2 * sinio * (3.0 + 5.0 * cosio) / (1.0 + cosio);
    else s.xlcof = -0.25 * kJ3oJ2 * sinio * (3.0 + 5.0 * cosio) / kTemp4;
    s.aycof = -0.5 * kJ3oJ2 * sinio;
    const double delmotemp = 1.0 + s.eta * std::cos(mo);
    s.delmo = delmotemp * delmotemp * delmotemp;
    s.sinmao = std::sin(mo);
    s.x7thm1 = 7.0 * cosio2 - 1.0;

    if (kTwoPi / s.no >= 225.0) {
        // deep space (SDP4)
        s.method = 'd';
        s.isimp = true;
        DeepInit d;
        dscom(s, d);
        dsinit(s, d);
    }
    if (!s.isimp) {
        const double cc1sq = s.cc1 * s.cc1;
        s.d2 = 4.0 * ao * tsi * cc1sq;
        const double temp = s.d2 * tsi * s.cc1 / 3.0;
        s.d3 = (17.0 * ao + sfour) * temp;
        s.d4 = 0.5 * temp * ao * tsi * (221.0 * ao + 31.0 * sfour) * s.cc1;
        s.t3cof = s.d2 + 2.0 * cc1sq;
        s.t4cof = 0.25 * (3.0 * s.d3 + s.cc1 * (12.0 * s.d2 + 10.0 * cc1sq));
        s.t5cof = 0.2 * (3.0 * s.d4 + 12.0 * s.cc1 * s.d3 + 6.0 * s.d2 * s.d2 + 15.0 * cc1sq * (2.0 * s.d2 + cc1sq));
    }
    s.valid = true;
    // The epoch itself must propagate (sub-orbital or otherwise unusable elements are refused here)
    double r[3], v[3];
    const SgpStatus st = sgp4Propagate(s, 0.0, r, v);
    if (st != SgpStatus::Ok) {
        s.valid = false;
        s.initStatus = st == SgpStatus::Decayed ? SgpStatus::SubOrbital : st;
        return false;
    }
    s.initStatus = SgpStatus::Ok;
    return true;
}

bool sgp4Init(const Tle& t, Satellite& sat) {
    const double xpdotp = 1440.0 / kTwoPi;  // rev/day -> rad/min
    const JulianDate epoch = julianFromYearDay(t.epochYear, t.epochDay);
    return sgp4InitElements(sat, t.catalogNumber, epoch, t.bstar, t.eccentricity, t.argPerigeeDeg * kDeg2Rad, t.inclinationDeg * kDeg2Rad,
                            t.meanAnomalyDeg * kDeg2Rad, t.meanMotionRevPerDay / xpdotp, t.raanDeg * kDeg2Rad);
}

SgpStatus sgp4PropagateAt(const Satellite& s, const JulianDate& when, double r[3], double v[3]) {
    const double tsince = ((when.whole - s.jdEpochWhole) + (when.frac - s.jdEpochFrac)) * 1440.0;
    return sgp4Propagate(s, tsince, r, v);
}

SgpStatus sgp4Propagate(const Satellite& s, double t, double r[3], double v[3]) {
    r[0] = r[1] = r[2] = 0.0;
    v[0] = v[1] = v[2] = 0.0;
    if (!s.valid) return s.initStatus == SgpStatus::Ok ? SgpStatus::NotInitialised : s.initStatus;
    if (!std::isfinite(t) || std::fabs(t) > kMaxTsinceMin) return SgpStatus::TimeOutOfRange;
    if (s.irez != 0 && std::fabs(t) > kMaxResonantTsinceMin) return SgpStatus::TimeOutOfRange;  // the resonance integrator restarts from the epoch on every call

    const double vkmpersec = kRe * kXke / 60.0;
    // secular gravity and atmospheric drag
    const double xmdf = s.mo + s.mdot * t;
    const double argpdf = s.argpo + s.argpdot * t;
    const double nodedf = s.nodeo + s.nodedot * t;
    double argpm = argpdf;
    double mm = xmdf;
    const double t2 = t * t;
    double nodem = nodedf + s.nodecf * t2;
    double tempa = 1.0 - s.cc1 * t;
    double tempe = s.bstar * s.cc4 * t;
    double templ = s.t2cof * t2;
    if (!s.isimp) {
        const double delomg = s.omgcof * t;
        const double delmtemp = 1.0 + s.eta * std::cos(xmdf);
        const double delm = s.xmcof * (delmtemp * delmtemp * delmtemp - s.delmo);
        const double temp = delomg + delm;
        mm = xmdf + temp;
        argpm = argpdf - temp;
        const double t3 = t2 * t;
        const double t4 = t3 * t;
        tempa = tempa - s.d2 * t2 - s.d3 * t3 - s.d4 * t4;
        tempe = tempe + s.bstar * s.cc5 * (std::sin(mm) - s.sinmao);
        templ = templ + s.t3cof * t3 + t4 * (s.t4cof + t * s.t5cof);
    }
    double nm = s.no;
    double em = s.ecco;
    double inclm = s.inclo;
    if (s.method == 'd') dspace(s, t, em, argpm, inclm, mm, nodem, nm);
    if (nm <= 0.0) return SgpStatus::MeanMotionNotPositive;
    const double am = std::pow(kXke / nm, kX2o3) * tempa * tempa;
    nm = kXke / std::pow(am, 1.5);
    em = em - tempe;
    if (em >= 1.0 || em < -0.001) return SgpStatus::EccentricityRange;
    if (em < 1.0e-6) em = 1.0e-6;
    mm = mm + s.no * templ;
    double xlm = mm + argpm + nodem;
    nodem = wrap2pi(nodem);
    argpm = wrap2pi(argpm);
    xlm = wrap2pi(xlm);
    mm = wrap2pi(xlm - argpm - nodem);

    const double sinim = std::sin(inclm);
    const double cosim = std::cos(inclm);
    // lunar-solar periodics
    double ep = em, xincp = inclm, argpp = argpm, nodep = nodem, mp = mm;
    double sinip = sinim, cosip = cosim;
    double aycof = s.aycof, xlcof = s.xlcof, con41 = s.con41, x1mth2 = s.x1mth2, x7thm1 = s.x7thm1;
    if (s.method == 'd') {
        dpper(s, t, ep, xincp, nodep, argpp, mp);
        if (xincp < 0.0) {
            xincp = -xincp;
            nodep = nodep + kPi;
            argpp = argpp - kPi;
        }
        if (ep < 0.0 || ep > 1.0) return SgpStatus::PerturbedEccentricity;
        sinip = std::sin(xincp);
        cosip = std::cos(xincp);
        aycof = -0.5 * kJ3oJ2 * sinip;
        if (std::fabs(cosip + 1.0) > 1.5e-12) xlcof = -0.25 * kJ3oJ2 * sinip * (3.0 + 5.0 * cosip) / (1.0 + cosip);
        else xlcof = -0.25 * kJ3oJ2 * sinip * (3.0 + 5.0 * cosip) / kTemp4;
    }
    // long-period periodics
    const double axnl = ep * std::cos(argpp);
    double temp = 1.0 / (am * (1.0 - ep * ep));
    const double aynl = ep * std::sin(argpp) + temp * aycof;
    const double xl = mp + argpp + nodep + temp * xlcof * axnl;
    // Kepler's equation
    const double u = wrap2pi(xl - nodep);
    double eo1 = u, tem5 = 9999.9, sineo1 = 0, coseo1 = 0;
    for (int ktr = 1; std::fabs(tem5) >= 1.0e-12 && ktr <= 10; ktr++) {
        sineo1 = std::sin(eo1);
        coseo1 = std::cos(eo1);
        tem5 = 1.0 - coseo1 * axnl - sineo1 * aynl;
        tem5 = (u - aynl * coseo1 + axnl * sineo1 - eo1) / tem5;
        if (std::fabs(tem5) >= 0.95) tem5 = tem5 > 0.0 ? 0.95 : -0.95;
        eo1 += tem5;
    }
    // short-period preliminary quantities
    const double ecose = axnl * coseo1 + aynl * sineo1;
    const double esine = axnl * sineo1 - aynl * coseo1;
    const double el2 = axnl * axnl + aynl * aynl;
    const double pl = am * (1.0 - el2);
    if (pl < 0.0) return SgpStatus::SemiLatusRectumNegative;
    const double rl = am * (1.0 - ecose);
    const double rdotl = std::sqrt(am) * esine / rl;
    const double rvdotl = std::sqrt(pl) / rl;
    const double betal = std::sqrt(1.0 - el2);
    temp = esine / (1.0 + betal);
    const double sinu = am / rl * (sineo1 - aynl - axnl * temp);
    const double cosu = am / rl * (coseo1 - axnl + aynl * temp);
    double su = std::atan2(sinu, cosu);
    const double sin2u = (cosu + cosu) * sinu;
    const double cos2u = 1.0 - 2.0 * sinu * sinu;
    temp = 1.0 / pl;
    const double t1 = 0.5 * kJ2 * temp;
    const double t2s = t1 * temp;
    if (s.method == 'd') {
        const double cosisq = cosip * cosip;
        con41 = 3.0 * cosisq - 1.0;
        x1mth2 = 1.0 - cosisq;
        x7thm1 = 7.0 * cosisq - 1.0;
    }
    const double mrt = rl * (1.0 - 1.5 * t2s * betal * con41) + 0.5 * t1 * x1mth2 * cos2u;
    su = su - 0.25 * t2s * x7thm1 * sin2u;
    const double xnode = nodep + 1.5 * t2s * cosip * sin2u;
    const double xinc = xincp + 1.5 * t2s * cosip * sinip * cos2u;
    const double mvt = rdotl - nm * t1 * x1mth2 * sin2u / kXke;
    const double rvdot = rvdotl + nm * t1 * (x1mth2 * cos2u + 1.5 * con41) / kXke;
    // orientation vectors
    const double sinsu = std::sin(su), cossu = std::cos(su), snod = std::sin(xnode), cnod = std::cos(xnode);
    const double sini = std::sin(xinc), cosi = std::cos(xinc);
    const double xmx = -snod * cosi, xmy = cnod * cosi;
    const double ux = xmx * sinsu + cnod * cossu;
    const double uy = xmy * sinsu + snod * cossu;
    const double uz = sini * sinsu;
    const double vx = xmx * cossu - cnod * sinsu;
    const double vy = xmy * cossu - snod * sinsu;
    const double vz = sini * cossu;
    // position and velocity (km, km/s)
    const double mr = mrt * kRe;
    const double rr[3] = {mr * ux, mr * uy, mr * uz};
    const double vv[3] = {(mvt * ux + rvdot * vx) * vkmpersec, (mvt * uy + rvdot * vy) * vkmpersec, (mvt * uz + rvdot * vz) * vkmpersec};
    if (mrt < 1.0) return SgpStatus::Decayed;
    for (int i = 0; i < 3; i++)
        if (!std::isfinite(rr[i]) || !std::isfinite(vv[i])) return SgpStatus::NotFinite;
    for (int i = 0; i < 3; i++) {
        r[i] = rr[i];
        v[i] = vv[i];
    }
    return SgpStatus::Ok;
}

}  // namespace zeesdr::orbit
