// Conversion between spaces, planned at compile time (decision 0033).
//
// convert<Dst>(c) walks from c's space up to the nearest space Dst also descends from,
// then down to Dst. Each linear step is a matrix; consecutive matrices are multiplied at
// compile time, so linear sRGB -> XYZ -> linear Display P3 is one matrix, and sRGB to
// Display P3 is decode, one matrix, encode. Out-of-range values pass through unchanged:
// conversion never clips, maps a gamut or changes the reference white.
//
// Spaces under different whites have no common ancestor. Converting between them needs
// a chromatic adaptation, named by the caller: convert<lab<d50>>(c, bradford{}). The
// adaptation is one more matrix and fuses with its neighbours.
//
// Arithmetic is in double; a float color is rounded once, at the end.
#pragma once

#include <cstddef>
#include <functional>
#include <span>
#include <type_traits>

#include <vtr/color/space.hpp>

namespace vtr::color {

// ---------------------------------------------------------------------------------------
// Chromatic adaptation transforms: von Kries scaling in a cone-like space given by M.
// They estimate corresponding colors; they are not exact, which is why none is implicit.

struct bradford { // Lam (1985), as in ICC v4 and CSS Color 4
  static constexpr mat3 m = {
      {{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}}};
};
struct cat02 { // CIECAM02 (CIE 159:2004)
  static constexpr mat3 m = {
      {{0.7328, 0.4296, -0.1624}, {-0.7036, 1.6975, 0.0061}, {0.0030, 0.0136, 0.9834}}};
};
struct cat16 { // CAM16 (Li et al., 2017)
  static constexpr mat3 m = {{{0.401288, 0.650173, -0.051461},
                              {-0.250268, 1.204414, 0.045854},
                              {-0.002079, 0.048952, 0.953127}}};
};
struct von_kries { // Hunt-Pointer-Estevez cones, normalized to D65
  static constexpr mat3 m = {
      {{0.40024, 0.70760, -0.08081}, {-0.22630, 1.16532, 0.04570}, {0, 0, 0.91822}}};
};
struct xyz_scaling { // scaling X, Y, Z directly; the crudest
  static constexpr mat3 m = identity3;
};

template <class A>
concept adaptation_method = requires {
  { A::m } -> std::convertible_to<mat3>;
};

// The matrix taking XYZ under white From to the corresponding XYZ under white To.
template <adaptation_method A, white_point From, white_point To>
constexpr mat3 adaptation_matrix() noexcept {
  const vec3 s = A::m * white_xyz<From>;
  const vec3 d = A::m * white_xyz<To>;
  return inverse(A::m) * diagonal({d[0] / s[0], d[1] / s[1], d[2] / s[2]}) * A::m;
}

namespace detail {

template <class... T>
struct list {
  static constexpr std::size_t size = sizeof...(T);
};

template <class T, class L>
struct prepend;
template <class T, class... U>
struct prepend<T, list<U...>> {
  using type = list<T, U...>;
};

// list<S, parent of S, ..., root>
template <class S>
struct chain {
  using type = typename prepend<S, typename chain<typename S::parent>::type>::type;
};
template <>
struct chain<void> {
  using type = list<>;
};

template <class T, class L>
struct contains : std::false_type {};
template <class T, class... U>
struct contains<T, list<U...>> : std::bool_constant<(std::is_same_v<T, U> || ...)> {};

// The first space of L (a chain) that Other also contains; void if none.
template <class L, class Other>
struct first_common {
  using type = void;
};
template <class H, class... T, class Other>
struct first_common<list<H, T...>, Other> {
  using type = std::conditional_t<contains<H, Other>::value, H,
                                  typename first_common<list<T...>, Other>::type>;
};

template <class L>
struct last;
template <class H>
struct last<list<H>> {
  using type = H;
};
template <class H, class... T>
  requires(sizeof...(T) > 0)
struct last<list<H, T...>> {
  using type = typename last<list<T...>>::type;
};
template <class S>
using root_t = typename last<typename chain<S>::type>::type;

// Operations. Each has `static constexpr vec3 apply(const vec3&)`.
template <mat3 M>
struct linear_op {
  static constexpr mat3 matrix = M;
  static constexpr vec3 apply(const vec3& v) noexcept { return M * v; }
};
template <class S>
struct up_op {
  static constexpr vec3 apply(const vec3& v) noexcept { return S::to_parent(v); }
};
template <class S>
struct down_op {
  static constexpr vec3 apply(const vec3& v) noexcept { return S::from_parent(v); }
};

template <class S>
struct up_step {
  using type = up_op<S>;
};
template <linear_step S>
struct up_step<S> {
  using type = linear_op<mat3(S::to_parent_matrix)>;
};
template <class S>
struct down_step {
  using type = down_op<S>;
};
template <linear_step S>
struct down_step<S> {
  using type = linear_op<inverse(S::to_parent_matrix)>;
};

template <class T>
struct is_linear_op : std::false_type {};
template <mat3 M>
struct is_linear_op<linear_op<M>> : std::true_type {};

// Plans are built newest-first: the head is the last operation to run. Pushing a matrix
// onto a matrix multiplies them.
template <class Op, class Plan>
struct push {
  using type = typename prepend<Op, Plan>::type;
};
template <class Op, class H, class... T>
  requires(is_linear_op<Op>::value && is_linear_op<H>::value)
struct push<Op, list<H, T...>> {
  using type = list<linear_op<Op::matrix * H::matrix>, T...>;
};

// Up steps from the front of a chain until (excluding) Stop.
template <class Plan, class Chain, class Stop>
struct climb;
template <class Plan, class Stop>
struct climb<Plan, list<>, Stop> {
  using type = Plan;
};
template <class Plan, class H, class... T, class Stop>
struct climb<Plan, list<H, T...>, Stop> {
  using type =
      typename climb<typename push<typename up_step<H>::type, Plan>::type, list<T...>, Stop>::type;
};
template <class Plan, class H, class... T, class Stop>
  requires std::is_same_v<H, Stop>
struct climb<Plan, list<H, T...>, Stop> {
  using type = Plan;
};

// Down steps for the spaces of a chain before Stop, in reverse (root side first).
template <class Plan, class Chain, class Stop>
struct descend;
template <class Plan, class Stop>
struct descend<Plan, list<>, Stop> {
  using type = Plan;
};
template <class Plan, class H, class... T, class Stop>
  requires std::is_same_v<H, Stop>
struct descend<Plan, list<H, T...>, Stop> {
  using type = Plan;
};
template <class Plan, class H, class... T, class Stop>
struct descend<Plan, list<H, T...>, Stop> {
  // First everything above H, then H's own step.
  using above = typename descend<Plan, list<T...>, Stop>::type;
  using type = typename push<typename down_step<H>::type, above>::type;
};

// Runs a newest-first plan: the tail's operations, then the head's.
template <class... Ops>
constexpr vec3 run(list<Ops...>, const vec3& v) noexcept;
template <class H, class... T>
constexpr vec3 run_head(const vec3& v) noexcept {
  return H::apply(run(list<T...>{}, v));
}
template <class... Ops>
constexpr vec3 run(list<Ops...>, const vec3& v) noexcept {
  if constexpr (sizeof...(Ops) == 0)
    return v;
  else
    return run_head<Ops...>(v);
}

template <class Src, class Dst>
using common_t = typename first_common<typename chain<Src>::type, typename chain<Dst>::type>::type;

template <class Src, class Dst>
struct plan {
  using meet = common_t<Src, Dst>;
  using up = typename climb<list<>, typename chain<Src>::type, meet>::type;
  using type = typename descend<up, typename chain<Dst>::type, meet>::type;
};

// Src up to its root, the adaptation, then down from Dst's root.
template <class Src, class Dst, class A>
struct adapted_plan {
  using from = root_t<Src>;
  using to = root_t<Dst>;
  using up = typename climb<list<>, typename chain<Src>::type, from>::type;
  template <bool Same, class = void>
  struct with_adaptation {
    using type = up;
  };
  template <class Dummy>
  struct with_adaptation<false, Dummy> {
    using type =
        typename push<linear_op<adaptation_matrix<A, typename from::white, typename to::white>()>,
                      up>::type;
  };
  using adapted = typename with_adaptation<std::is_same_v<from, to>>::type;
  // Same white: the ordinary plan, which stops at the nearest common space.
  using type = std::conditional_t<std::is_same_v<from, to>, typename plan<Src, Dst>::type,
                                  typename descend<adapted, typename chain<Dst>::type, to>::type>;
};

} // namespace detail

// Src converts to Dst without an adaptation: they share a reference white.
template <class Src, class Dst>
concept convertible =
    color_space<Src> && color_space<Dst> && !std::is_void_v<detail::common_t<Src, Dst>>;

// Number of operations a conversion runs after fusion (for tests and footprint claims).
template <class Src, class Dst>
inline constexpr std::size_t plan_length = detail::plan<Src, Dst>::type::size;
template <class Src, class Dst, class A>
inline constexpr std::size_t adapted_plan_length = detail::adapted_plan<Src, Dst, A>::type::size;

template <class Dst, class Src, class T>
[[nodiscard]] constexpr color<Dst, T> convert(const color<Src, T>& c) noexcept {
  static_assert(convertible<Src, Dst>,
                "these spaces have different reference whites: name an adaptation, "
                "convert<Dst>(c, bradford{})");
  if constexpr (convertible<Src, Dst>) { // only the assertion above when not
    const vec3 v = detail::run(typename detail::plan<Src, Dst>::type{},
                               vec3{static_cast<double>(c.c[0]), static_cast<double>(c.c[1]),
                                    static_cast<double>(c.c[2])});
    return {{static_cast<T>(v[0]), static_cast<T>(v[1]), static_cast<T>(v[2])}};
  } else {
    return {};
  }
}

// Conversion through XYZ with an explicit chromatic adaptation between the two roots
// (none when the whites are the same).
template <class Dst, class Src, class T, adaptation_method A>
[[nodiscard]] constexpr color<Dst, T> convert(const color<Src, T>& c, A) noexcept {
  const vec3 v = detail::run(
      typename detail::adapted_plan<Src, Dst, A>::type{},
      vec3{static_cast<double>(c.c[0]), static_cast<double>(c.c[1]), static_cast<double>(c.c[2])});
  return {{static_cast<T>(v[0]), static_cast<T>(v[1]), static_cast<T>(v[2])}};
}

// A conversion as an object, for bulk use. Stateless; apply() converts a span.
template <class Src, class Dst, class T = float, class A = void>
struct transform {
  using source = Src;
  using destination = Dst;

  [[nodiscard]] constexpr color<Dst, T> operator()(const color<Src, T>& c) const noexcept {
    if constexpr (std::is_void_v<A>)
      return convert<Dst>(c);
    else
      return convert<Dst>(c, A{});
  }

  // Converts in[i] into out[i]. Returns false, converting nothing, when out is shorter
  // than in, or when the two spans overlap: color<Src> and color<Dst> are different
  // types, so in-place conversion would read one through the other, and a shifted
  // overlap would read elements already overwritten. Convert into a separate buffer.
  constexpr bool apply(std::span<const color<Src, T>> in,
                       std::span<color<Dst, T>> out) const noexcept {
    if (out.size() < in.size())
      return false;
    if (!in.empty() && !std::is_constant_evaluated()) {
      // std::less gives a total order over pointers into unrelated objects.
      const std::less<const void*> before;
      const void* ib = in.data();
      const void* ie = in.data() + in.size();
      const void* ob = out.data();
      const void* oe = out.data() + out.size();
      if (before(ib, oe) && before(ob, ie))
        return false;
    }
    for (std::size_t i = 0; i < in.size(); ++i)
      out[i] = (*this)(in[i]);
    return true;
  }
};

} // namespace vtr::color
