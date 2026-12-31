// tfi 2026
// criminal bodge for targeting unpatched clang-p2996, reevaluate once mainline clang has reflection, contracts and std::simd
#pragma once

#include <concepts>
#include <meta>
#include <type_traits>
#include <vector>

// remove preconditions, downgrade assertions to plain checks until contracts
#define contract_assert( ... ) ( ( __VA_ARGS__ ) ? void() : __builtin_trap() )
#define pre( ... )

namespace std
{
	template < class T, size_t N >
	using inplace_vector = vector< T >;
}

namespace std::experimental
{
	template < class F >
	struct scope_exit
	{
		F m_Function;
		~scope_exit() { m_Function(); }
	};
}

namespace std::meta
{
	struct exception
	{
		consteval exception( const char8_t *, info ) {}
	};

	consteval auto annotations_of_with_type( info item, info type ) { return annotations_of( item, type ); }
}

namespace std::inline _LIBCPP_ABI_NAMESPACE::simd
{
	struct mask4
	{
		typedef int Native_t __attribute__( ( vector_size( 16 ) ) );
		Native_t m;

		mask4() = default;
		constexpr explicit mask4( Native_t n ) : m( n ) {}
		constexpr explicit mask4( same_as< bool > auto b ) : m { -b, -b, -b, -b } {}
		template < class F > requires requires( F f ) { { f( 0 ) } -> convertible_to< bool >; }
		constexpr explicit mask4( F &&f ) : m { -bool( f( 0 ) ), -bool( f( 1 ) ), -bool( f( 2 ) ), -bool( f( 3 ) ) } {}

		constexpr bool operator[]( int i ) const { return m[i]; }
		friend constexpr mask4 operator&&( mask4 a, mask4 b ) { return mask4( a.m & b.m ); }
		friend constexpr mask4 operator||( mask4 a, mask4 b ) { return mask4( a.m | b.m ); }
		constexpr mask4 operator!() const { return mask4( ~m ); }
	};

	template < class T, int N = 4 >
	struct vec
	{
		static_assert( N == 4 && sizeof( T ) == 4 );
		typedef T Native_t __attribute__( ( vector_size( 16 ) ) );
		using value_type = T;
		using mask_type = mask4;
		Native_t v;

		vec() = default;
		constexpr explicit vec( Native_t n ) : v( n ) {}
		template < class U > requires is_arithmetic_v< U >
		constexpr vec( U x ) : v { T( x ), T( x ), T( x ), T( x ) } {}
		template < class U > requires ( !same_as< T, U > )
		constexpr explicit vec( vec< U > o ) : v( __builtin_convertvector( o.v, Native_t ) ) {}
		template < class F > requires requires( F f ) { { f( 0 ) } -> convertible_to< T >; }
		constexpr explicit vec( F &&f ) : v { T( f( 0 ) ), T( f( 1 ) ), T( f( 2 ) ), T( f( 3 ) ) } {}

		template < class R > requires requires( const R &r ) { { *r.data() } -> convertible_to< T >; }
		constexpr explicit vec( const R &r ) : v { r.data()[0], r.data()[1], r.data()[2], r.data()[3] } { static_assert( sizeof( R ) == sizeof( v ) ); }

		constexpr explicit operator Native_t() const { return v; }
		constexpr T operator[]( int i ) const { return v[i]; }
		constexpr vec operator-() const { return vec( -v ); }

		friend constexpr vec operator+( vec a, vec b ) { return vec( a.v + b.v ); }
		friend constexpr vec operator-( vec a, vec b ) { return vec( a.v - b.v ); }
		friend constexpr vec operator*( vec a, vec b ) { return vec( a.v * b.v ); }
		friend constexpr vec operator/( vec a, vec b ) { return vec( a.v / b.v ); }
		friend constexpr vec operator|( vec a, vec b ) { return vec( a.v | b.v ); }
		friend constexpr vec operator^( vec a, vec b ) { return vec( a.v ^ b.v ); }
		friend constexpr vec operator<<( vec a, int n ) { return vec( a.v << n ); }
		friend constexpr vec operator>>( vec a, int n ) { return vec( a.v >> n ); }
		constexpr vec &operator+=( vec o ) { return *this = *this + o; }
		constexpr vec &operator-=( vec o ) { return *this = *this - o; }
		constexpr vec &operator*=( vec o ) { return *this = *this * o; }

		friend constexpr mask4 operator<( vec a, vec b ) { return mask4( a.v < b.v ); }
		friend constexpr mask4 operator>( vec a, vec b ) { return mask4( a.v > b.v ); }
		friend constexpr mask4 operator<=( vec a, vec b ) { return mask4( a.v <= b.v ); }
		friend constexpr mask4 operator>=( vec a, vec b ) { return mask4( a.v >= b.v ); }
		friend constexpr mask4 operator==( vec a, vec b ) { return mask4( a.v == b.v ); }
		friend constexpr mask4 operator!=( vec a, vec b ) { return mask4( a.v != b.v ); }
	};

	template < class T > constexpr vec< T > select( mask4 m, vec< T > a, vec< T > b ) { return vec< T >( m.m ? a.v : b.v ); }
	template < class T > constexpr vec< T > min( vec< T > a, vec< T > b ) { return vec< T >( b.v < a.v ? b.v : a.v ); }
	template < class T > constexpr vec< T > max( vec< T > a, vec< T > b ) { return vec< T >( a.v < b.v ? b.v : a.v ); }
	template < class T > constexpr vec< T > clamp( vec< T > v, vec< T > lo, vec< T > hi ) { return min( max( v, lo ), hi ); }
	template < class T > constexpr T reduce( vec< T > v ) { return v[0] + v[1] + v[2] + v[3]; }
	template < class T > constexpr T reduce_min( vec< T > v ) { v = min( v, vec< T >( __builtin_shufflevector( v.v, v.v, 2, 3, 0, 1 ) ) ); return v[1] < v[0] ? v[1] : v[0]; }
	template < class T > constexpr T reduce_max( vec< T > v ) { v = max( v, vec< T >( __builtin_shufflevector( v.v, v.v, 2, 3, 0, 1 ) ) ); return v[0] < v[1] ? v[1] : v[0]; }
	constexpr int reduce_count( mask4 m ) { return -( m.m[0] + m.m[1] + m.m[2] + m.m[3] ); }
	constexpr bool any_of( mask4 m ) { return __builtin_reduce_or( m.m ); }
	constexpr bool none_of( mask4 m ) { return !any_of( m ); }
}

using Float4 = std::simd::vec< float >;
[[gnu::always_inline]] inline Float4 Abs( Float4 a ) { return Float4( __builtin_elementwise_abs( a.v ) ); }
inline Float4 Sqrt( Float4 a ) { return Float4( __builtin_elementwise_sqrt( a.v ) ); }
inline Float4 Round( Float4 a ) { return Float4( __builtin_elementwise_round( a.v ) ); }
inline Float4 Trunc( Float4 a ) { return Float4( __builtin_elementwise_trunc( a.v ) ); }
inline Float4 Sin( Float4 a ) { return Float4( __builtin_elementwise_sin( a.v ) ); }
inline Float4 Cos( Float4 a ) { return Float4( __builtin_elementwise_cos( a.v ) ); }
inline Float4 Pow( Float4 a, Float4 b ) { return Float4( __builtin_elementwise_pow( a.v, b.v ) ); }
inline Float4 Atan2( Float4 a, Float4 b ) { return Float4( [&]( int i ) { return __builtin_atan2f( a[i], b[i] ); } ); }
