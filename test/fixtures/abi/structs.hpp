// Corpus for test/parser/test_abi_layout.cpp.
//
// The test both COMPILES this file and feeds its text to the lightweight
// parser, then compares the parser's numbers with the compiler's own sizeof /
// alignof. Add a struct here (and to the list in the test) whenever a layout
// bug is fixed. Function bodies are never needed: nothing is instantiated.
#pragma once

#include <any>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>
#define MAXN 32
constexpr int kLen = 10;
enum Color { Red, Green };
enum class Small : uint8_t { A, B };
struct Vec3 { float x, y, z; };
struct HasVec { char a; std::vector<int> v; char b; };
struct HasStr { char a; std::string s; char b; };
struct MacroArr { char a; char name[MAXN]; double d; char c; };
struct ConstArr { char a; char name[kLen]; double d; char c; };
struct ExprArr { char a; char name[4*4]; double d; char c; };
struct EnumF { char a; Color c; char b; Small s; double d; char e; };
struct NestedRef { struct Inner { char c; Vec3 v; } in; char z; };
struct FinalS final { char a; double d; char b; };
struct Trail { char a; double d; char b; } __attribute__((packed));
struct AlignF { char a; alignas(16) int x; char b; };
struct alignas(32) AlignS { char a; double d; char b; };
struct Node { char c; struct Node* next; char d; };
struct UseStruct { char c; struct Vec3 v; char d; double e; };
struct B4 { int x; };
struct D4 : B4 { int y; double z; };
struct BraceInit { char a{1}; double d{2.0}; char b = 'x'; };
struct Wch { char a; wchar_t w; char b; char32_t c; uintptr_t p; char e; };
struct Arr { char a; std::array<int,4> v; char b; };
struct Opt { char a; std::optional<int> v; char b; };
struct At { char a; std::atomic<int> v; char b; double d; char e; };
struct PtrArr { char a; int* p[4]; char b; };
struct ConstPtr { char a; const char* const p; char b; };
struct FnArr { char a; void (*f[3])(int); char b; };
struct BF { int a:3; int b:5; char c; int d:9; };
struct BF2 { char c; int a:3; char d; };
struct BF3 { uint32_t a:3; uint32_t :0; uint32_t b:3; };
struct Anon { char a; union { int i; double d; }; char b; };
struct Anon2 { char a; struct { int i; double d; } n; char b; };
struct Empty {};
struct HasEmpty { Empty e; int x; char c;};
struct Rv { char a; int&& r; char c; };
typedef struct { char a; double d; char b; } TdAnon;
typedef struct TdN { char a; double d; char b; } TdN_t;
struct UseTd { char a; TdAnon t; char b; };
using Vec3Alias = Vec3;
struct UseAlias { char a; Vec3Alias v; char b; double q; char z; };
struct Ld { char a; long double l; char b; };
struct Op { char a; double d; bool operator==(const Op&) const = default; char b; };
struct Vd { virtual ~Vd() = default; char a; double d; char b; };
struct Flex { char a; double d; int n; char data[]; };
#if 0
#error don't break
#endif
#define CACHE 64
#define MULTI(x) \
  struct x { int a; };
#define Q_OBJECT
#define UPROPERTY(...)
#define API
template <class T> T identity(T v) { return v; }
struct AfterTpl { char a; int b; };
struct AfterTpl makeIt() { return {}; }
struct AfterFn { char a; double b; char c; };
enum class OpCode : unsigned short { Add = 1, Sub, Count = 7 };
enum Plain { P0, P1 = 4, P2, PMax };
struct PolyBase { virtual ~PolyBase(); int x; };
struct D1 : PolyBase { int y; };
struct D2 : D1 { char z; void f(); virtual void g(); };
struct NonPoly { int a; char b; };
struct D3 : NonPoly { char c; };
struct WithCtor { WithCtor(int); int a; char b; };
struct D4b : WithCtor { char c; };
struct D5 : NonPoly { virtual void f(); char c; };
struct EmptyB {};
struct D6 : EmptyB { int x; };
struct D7 : EmptyB { };
struct PrivB { char q; private: int a; char b; };
struct D8 : PrivB { char c; };
struct D9 : D8 { char d; };
class API Exported { public: char a; double b; };
struct Std1 { char a; std::map<std::string, std::vector<int>> m; char b; std::unordered_map<int, std::pair<int,int>> u; std::set<int> s; };
struct Std2 { std::function<void(int, char)> cb; char c; std::unique_ptr<int> p; std::shared_ptr<int> q; std::weak_ptr<int> w; char d; };
struct Std3 { std::pair<char,double> p; char c; std::variant<int,double,char> v; std::variant<char,short> v2; std::optional<double> o; std::optional<std::string> os; };
struct Std4 { std::bitset<100> b; char c; std::chrono::nanoseconds n; std::chrono::steady_clock::time_point tp; std::string_view sv; std::span<int> sp; };
struct Std5 { std::mutex m; char c; std::thread t; std::condition_variable cv; std::any a; std::list<int> l; std::deque<int> d; std::queue<int> q; std::vector<bool> vb; };
struct Std6 { std::atomic<bool> b; std::atomic<uint64_t> u; std::atomic<char> c; std::byte by; std::array<std::array<char,3>,5> aa; };
struct Std7 { std::vector<int> a, b; std::vector<std::vector<int>> c{}; char z = ','; };
struct Pad { int a; char pad[CACHE - 2 * sizeof(int)]; int b; };
struct Pad2 { char buf[(1 << 4) + PMax]; long long x; char tail[P2]; };
struct MemFn { char a; int (PolyBase::*mf)(int) const; int PolyBase::*md; void (*arr[2][3])(int); int (*pa)[4]; };
struct Qt { Q_OBJECT
 public:
  UPROPERTY(EditAnywhere, Category="x")
  int hp = compute(3);
  UPROPERTY()
  double mana{2.0};
  bool alive{true}, dead = false;
  static int compute(int);
  Qt() : hp{1}, mana{2} { hp = 3; }
  bool operator<(const Qt& o) const { return hp < o.hp; }
  static constexpr int kN = 5;
  char nm[kN];
  using Self = Qt;
  Self* self;
};
struct Multi { unsigned long int a; long unsigned b; long long unsigned int c; short int d; signed char e; const volatile int f = 1; int *g, h, i[3]; };
struct NestU { char t; union { int i; double d; struct { char a, b; } s; }; union { float f; } n; char e; };
struct InnerVirt { struct V { virtual void f(); int x; }; char c; int d; };
struct InnerEnum { enum Kind { A, B, C } kind; enum class E2 : char { X } e; char c; Kind k2; };
namespace ns { struct T { double d; char c; }; namespace in { struct U { T t; char c; }; } }
struct UseNs { char c; ns::T t; ns::in::U u; ::ns::T v; };
struct BfA { char c; int a : 3; int b : 30; char d; };
struct BfB { uint8_t a : 3; uint8_t b : 6; uint16_t c : 9; uint32_t d : 31; };
struct BfC { int a : 1; int : 0; int b : 1; char c; long long e : 40; };
struct BfD { char a : 4; int : 20; char b; };
struct BfE { char a; long long b : 33; short c; bool d : 1; OpCode o : 4; };
struct __attribute__((packed)) PkB { char a; int b : 5; int c; };
struct Alg { alignas(64) char a; char b; int c; };
struct Alg2 { char a; __attribute__((aligned(16))) int b; char c; };
struct Alg3 { char a; Alg g; char c; };
#pragma pack(push, 1)
struct Pk1 { char a; int b; double c; };
#pragma pack(push, 2)
struct Pk2 { char a; int b; double c; };
#pragma pack(pop)
struct Pk1b { char a; int b; };
#pragma pack(pop)
struct NoPk { char a; int b; };
union Un { char c[5]; int i; short s; };
struct Big { char x[1'000]; int y[0x10]; long double ld; };
typedef int Triple[3];
typedef void (*Cb)(int);
typedef struct TagX { int a; char b; } TagX, *TagXP;
struct UseTds { char a; Triple t; char b; Cb cb; TagXP p; TagX x; };
using Fn = void (*)(int, int);
using Vec = std::vector<int>;
struct UseUs { char a; Fn f; Vec v; char b; };
struct Fin final : NonPoly { int q; };
struct Fwd;
struct UseFwd { Fwd* f; char c; struct Later* l; std::unique_ptr<Fwd> u; };
