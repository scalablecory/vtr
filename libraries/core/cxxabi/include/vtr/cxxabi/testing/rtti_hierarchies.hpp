// The class hierarchies the RTTI cases (rtti_cases.hpp) cast and throw: single, multiple
// and repeated bases, virtual diamonds, a class both a virtual and a non-virtual base,
// private and protected bases, a virtual base reached publicly and privately, two objects
// of one class sharing a virtual base, a deep mixed chain, non-polymorphic classes, and a
// class whose constructor casts itself. Each class holds a tag of its own, so a handler
// that reads its base's tag sees whether the object pointer was adjusted to that base.
// Tags are under 1000, below the handler numbers of rtti_catch_cases.hpp's answers.
// Include it only in a translation unit compiled with exceptions and RTTI.
#pragma once

namespace vtr::cxxabi::testing::rtti {

// A single chain: S0 <- S1 <- S2.
struct S0 {
  virtual ~S0() = default;
  int tag_s0 = 100;
};
struct S1 : S0 {
  int tag_s1 = 101;
};
struct S2 : S1 {
  int tag_s2 = 102;
};

// Two bases, the second not at offset 0.
struct L {
  virtual ~L() = default;
  int tag_l = 200;
};
struct R {
  virtual ~R() = default;
  int tag_r = 201;
};
struct LR : L, R {
  int tag_lr = 202;
};

// A base repeated along two non-virtual paths: ZZ holds two Z, and so two Z0.
struct Z0 {
  virtual ~Z0() = default;
  int tag_z0 = 299;
};
struct Z : Z0 {
  int tag_z = 300;
};
struct Z1 : Z {
  int tag_z1 = 301;
};
struct Z2 : Z {
  int tag_z2 = 302;
};
struct ZZ : Z1, Z2 {
  int tag_zz = 303;
};

// A virtual diamond: VV holds one V.
struct V {
  virtual ~V() = default;
  int tag_v = 400;
};
struct V1 : virtual V {
  int tag_v1 = 401;
};
struct V2 : virtual V {
  int tag_v2 = 402;
};
struct VV : V1, V2 {
  int tag_vv = 403;
};

// One class a non-virtual base (through W1) and a virtual base (through W2 and W3): WW
// holds two W, so neither converts from WW, which is what the cases test.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winaccessible-base"
struct W {
  virtual ~W() = default;
  int tag_w = 500;
};
struct W1 : W {
  int tag_w1 = 501;
};
struct W2 : virtual W {
  int tag_w2 = 502;
};
struct W3 : virtual W {
  int tag_w3 = 503;
};
struct WW : W1, W2, W3 {
  int tag_ww = 504;
};
#pragma GCC diagnostic pop

// A private and a protected base beside a public one.
struct P {
  virtual ~P() = default;
  int tag_p = 600;
};
struct Q {
  virtual ~Q() = default;
  int tag_q = 601;
};
struct PrivateP : private P, public Q {
  P* as_p() { return this; }
  int tag_private = 602;
};
struct ProtectedP : protected P, public Q {
  P* as_p() { return this; }
  int tag_protected = 603;
};

// A virtual base reached publicly (through G1) and privately (through G2).
struct G1 : virtual P {
  int tag_g1 = 701;
};
struct G2 : private virtual P {
  P* as_p() { return this; }
  int tag_g2 = 702;
};
struct GG : G1, G2 {
  int tag_gg = 703;
};

// Two objects of class K, each deriving virtually from the one V of KK.
struct K : virtual V {
  int tag_k = 801;
};
struct K1 : K {
  int tag_k1 = 802;
};
struct K2 : K {
  int tag_k2 = 803;
};
struct KK : K1, K2 {
  int tag_kk = 804;
};

// A deep chain mixing virtual and non-virtual edges, with a second base: D3 <- D2
// (virtual) and L; D2 <- D1 <- D0 (virtual).
struct D0 {
  virtual ~D0() = default;
  int tag_d0 = 900;
};
struct D1 : virtual D0 {
  int tag_d1 = 901;
};
struct D2 : D1 {
  int tag_d2 = 902;
};
struct D3 : virtual D2, L {
  int tag_d3 = 903;
};

// Classes with no virtual member, thrown by value: N12 holds two N0; NV one (virtual).
struct N0 {
  int tag_n0 = 50;
};
struct N1 : N0 {
  int tag_n1 = 51;
};
struct N2 : N0 {
  int tag_n2 = 52;
};
struct N12 : N1, N2 {
  int tag_n12 = 53;
};
struct NA : virtual N0 {
  int tag_na = 54;
};
struct NB : virtual N0 {
  int tag_nb = 55;
};
struct NV : NA, NB {
  int tag_nv = 56;
};

// A class that casts itself while its virtual base's constructor and its own run.
struct C0 {
  C0();
  C0(const C0&) = delete;
  C0& operator=(const C0&) = delete;
  virtual ~C0() = default;
  int seen_in_c0 = -1;
};
struct C1 : virtual C0 {
  C1();
  int seen_in_c1 = -1;
};
struct CC : C1 {
  int tag_cc = 990;
};

// An enumeration, for catch by an enumeration and by its underlying type.
enum class colour : int { red = 1, green = 2 };

} // namespace vtr::cxxabi::testing::rtti
