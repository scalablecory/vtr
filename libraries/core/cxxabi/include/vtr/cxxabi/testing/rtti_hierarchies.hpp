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

// The root of a single chain, S0 <- S1 <- S2.
struct S0 {
  virtual ~S0() = default;
  int tag_s0 = 100;
};
// The chain's middle class.
struct S1 : S0 {
  int tag_s1 = 101;
};
// The chain's most derived class.
struct S2 : S1 {
  int tag_s2 = 102;
};

// LR's first base, at offset 0.
struct L {
  virtual ~L() = default;
  int tag_l = 200;
};
// LR's second base, not at offset 0.
struct R {
  virtual ~R() = default;
  int tag_r = 201;
};
// A class with two bases.
struct LR : L, R {
  int tag_lr = 202;
};

// The base of Z, so a cast can start below the repeated Z.
struct Z0 {
  virtual ~Z0() = default;
  int tag_z0 = 299;
};
// The base ZZ holds twice, along two non-virtual paths.
struct Z : Z0 {
  int tag_z = 300;
};
// ZZ's first path to Z.
struct Z1 : Z {
  int tag_z1 = 301;
};
// ZZ's second path to Z.
struct Z2 : Z {
  int tag_z2 = 302;
};
// A class holding two Z (and two Z0).
struct ZZ : Z1, Z2 {
  int tag_zz = 303;
};

// The shared base of a virtual diamond (VV), and of K.
struct V {
  virtual ~V() = default;
  int tag_v = 400;
};
// The diamond's first side.
struct V1 : virtual V {
  int tag_v1 = 401;
};
// The diamond's second side.
struct V2 : virtual V {
  int tag_v2 = 402;
};
// A virtual diamond: one V.
struct VV : V1, V2 {
  int tag_vv = 403;
};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winaccessible-base"
// A base WW holds both non-virtually (through W1) and virtually (through W2 and W3), so
// neither converts from WW, which is what the cases test.
struct W {
  virtual ~W() = default;
  int tag_w = 500;
};
// WW's non-virtual path to W.
struct W1 : W {
  int tag_w1 = 501;
};
// WW's first virtual path to W.
struct W2 : virtual W {
  int tag_w2 = 502;
};
// WW's second virtual path to W.
struct W3 : virtual W {
  int tag_w3 = 503;
};
// A class holding two W.
struct WW : W1, W2, W3 {
  int tag_ww = 504;
};
#pragma GCC diagnostic pop

// A base the classes below hold privately or protectedly, and G1 and G2 virtually.
struct P {
  virtual ~P() = default;
  int tag_p = 600;
};
// The public base beside P.
struct Q {
  virtual ~Q() = default;
  int tag_q = 601;
};
// A private base beside a public one; `as_p` reaches the private base.
struct PrivateP : private P, public Q {
  P* as_p() { return this; }
  int tag_private = 602;
};
// A protected base beside a public one.
struct ProtectedP : protected P, public Q {
  P* as_p() { return this; }
  int tag_protected = 603;
};

// GG's public path to its virtual P.
struct G1 : virtual P {
  int tag_g1 = 701;
};
// GG's private path to its virtual P.
struct G2 : private virtual P {
  P* as_p() { return this; }
  int tag_g2 = 702;
};
// A virtual base reached publicly (through G1) and privately (through G2).
struct GG : G1, G2 {
  int tag_gg = 703;
};

// A class KK holds twice, each deriving virtually from KK's one V.
struct K : virtual V {
  int tag_k = 801;
};
// KK's first path to K.
struct K1 : K {
  int tag_k1 = 802;
};
// KK's second path to K.
struct K2 : K {
  int tag_k2 = 803;
};
// Two K sharing one V.
struct KK : K1, K2 {
  int tag_kk = 804;
};

// The root of a deep chain mixing virtual and non-virtual edges.
struct D0 {
  virtual ~D0() = default;
  int tag_d0 = 900;
};
// D0 as a virtual base.
struct D1 : virtual D0 {
  int tag_d1 = 901;
};
// A non-virtual step.
struct D2 : D1 {
  int tag_d2 = 902;
};
// The chain as a virtual base beside L.
struct D3 : virtual D2, L {
  int tag_d3 = 903;
};

// A class with no virtual member, which N12 holds twice and NV once (virtually).
struct N0 {
  int tag_n0 = 50;
};
// N12's first path to N0.
struct N1 : N0 {
  int tag_n1 = 51;
};
// N12's second path to N0.
struct N2 : N0 {
  int tag_n2 = 52;
};
// Two N0, thrown by value.
struct N12 : N1, N2 {
  int tag_n12 = 53;
};
// NV's first virtual path to N0.
struct NA : virtual N0 {
  int tag_na = 54;
};
// NV's second virtual path to N0.
struct NB : virtual N0 {
  int tag_nb = 55;
};
// One virtual N0, thrown by value.
struct NV : NA, NB {
  int tag_nv = 56;
};

// A virtual base whose constructor casts the object under construction.
struct C0 {
  C0();
  C0(const C0&) = delete;
  C0& operator=(const C0&) = delete;
  virtual ~C0() = default;
  int seen_in_c0 = -1;
};
// A class whose constructor casts the object under construction.
struct C1 : virtual C0 {
  C1();
  int seen_in_c1 = -1;
};
// The most derived class of the construction case.
struct CC : C1 {
  int tag_cc = 990;
};

// An enumeration, for catch by an enumeration and by its underlying type.
enum class colour : int { red = 1, green = 2 };

} // namespace vtr::cxxabi::testing::rtti
