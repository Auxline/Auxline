// SPDX-License-Identifier: Apache-2.0
typedef struct sink {
 char *out;
 uz cap, len;
} sink;
static void ch(sink *s, char c) {
 if(s->len + 1 < s->cap) s->out[s->len]= c;
 ++s->len;
}
static void emit(sink *s, const char *text, uz n) {
 if(s->len + 1 < s->cap) memcpy(s->out + s->len, text, n < s->cap - s->len - 1 ? n : s->cap - s->len - 1);
 s->len+= n;
}
static void pad(sink *s, char c, int n) {
 while(n-- > 0) ch(s, c);
}
static double scale10(double v, int e) {
 static const double tab[]= {1e1, 1e2, 1e4, 1e8, 1e16, 1e32, 1e64, 1e128, 1e256};
 for(int i= 0; e; ++i, e/= 2)
  if(e & 1) v= e > 0 ? v * tab[i] : v / tab[i];
 return v;
}
static int revdigits(char *num, u64 value, unsigned base, int upper) {
 int n= 0;
 do {
  const unsigned digit= (unsigned)(value % base);
  num[n++]= (char)(digit < 10 ? '0' + digit : (upper ? 'A' : 'a') + digit - 10), value/= base;
 } while(value);
 return n;
}
static u64 rounded(double v) {
 const u64 whole= (u64)v;
 return whole + (v - (double)whole > 0.5 || (v - (double)whole == 0.5 && whole & 1));
}
static void putfloat(sink *s, double v, int prec, int conv) {
 u64 bits;
 memcpy(&bits, &v, 8);
 if(bits >> 63) ch(s, '-'), v= -v;
 char num[24];
 if(conv == 'f') {
  u64 whole= (u64)v, part= rounded((v - (double)whole) * scale10(1, prec));
  if(part >= (u64)scale10(1, prec)) ++whole, part= 0;
  int n= revdigits(num, whole, 10, 0);
  while(n) ch(s, num[--n]);
  ch(s, '.');
  for(int i= prec; i--;) num[i]= (char)('0' + part % 10), part/= 10;
  emit(s, num, (uz)prec);
  return;
 }
 if(prec <= 0) prec= prec < 0 ? 6 : 1;
 int exp= 0;
 if(v != 0) {
  exp= (int)(((int)(bits >> 52 & 0x7ff) - 1023) * 0.30103);
  v= scale10(v, -exp);
  while(v >= 10) v/= 10, ++exp;
  while(v < 1) v*= 10, --exp;
 }
 u64 digits= rounded(v * scale10(1, prec - 1));
 if(digits >= (u64)scale10(1, prec)) digits/= 10, ++exp;
 for(int i= prec; i--;) num[i]= (char)('0' + digits % 10), digits/= 10;
 int last= prec;
 while(last > 1 && num[last - 1] == '0') --last;
 if(exp < -4 || exp >= prec) {
  ch(s, num[0]);
  if(last > 1) ch(s, '.'), emit(s, num + 1, (uz)last - 1);
  ch(s, 'e'), ch(s, exp < 0 ? '-' : '+');
  if(exp < 0) exp= -exp;
  if(exp < 10) ch(s, '0');
  int n= revdigits(num, (u64)exp, 10, 0);
  while(n) ch(s, num[--n]);
 } else if(exp >= 0) {
  emit(s, num, (uz)(exp + 1 < last ? exp + 1 : last));
  pad(s, '0', exp + 1 - last);
  if(last > exp + 1) ch(s, '.'), emit(s, num + exp + 1, (uz)(last - exp - 1));
 } else {
  emit(s, "0.", 2);
  pad(s, '0', -exp - 1);
  emit(s, num, (uz)last);
 }
}
int vsnprintf(char *restrict out, uz cap, const char *restrict format, vlist args) {
 sink s= {out, cap, 0};
 for(const char *f= format; *f; ++f) {
  if(*f != '%') {
   ch(&s, *f);
   continue;
  }
  int left= *++f == '-', zero= *f == '0', width= 0, prec= -1, length= 0;
  f+= left || zero;
  while(*f >= '0' && *f <= '9') width= width * 10 + *f++ - '0';
  if(*f == '.') {
   prec= 0, ++f;
   if(*f == '*') prec= vnext(args, int), ++f;
   else
    while(*f >= '0' && *f <= '9') prec= prec * 10 + *f++ - '0';
  }
  while(*f == 'l' || *f == 'z') ++length, ++f;
  const int conv= *f;
  if(conv == '%') {
   ch(&s, '%');
   continue;
  }
  if(conv == 's' || conv == 'c') {
   const char *text= conv == 's' ? vnext(args, const char *) : (char[]){(char)vnext(args, int), 0};
   uz n= 0;
   while((prec < 0 || n < (uz)prec) && text[n]) ++n;
   if(!left) pad(&s, ' ', width - (int)n);
   emit(&s, text, n);
   if(left) pad(&s, ' ', width - (int)n);
   continue;
  }
  if(conv == 'f' || conv == 'g') {
   putfloat(&s, vnext(args, double), prec, conv);
   continue;
  }
  u64 value;
  int neg= 0;
  if(conv == 'd') {
   const i64 v= length ? vnext(args, i64) : vnext(args, int);
   neg= v < 0, value= neg ? 0 - (u64)v : (u64)v;
  } else value= length ? vnext(args, u64) : vnext(args, unsigned);
  char num[24];
  const int n= revdigits(num, value, conv == 'x' || conv == 'X' ? 16 : 10, conv == 'X');
  if(!left && !zero) pad(&s, ' ', width - n - neg);
  if(neg) ch(&s, '-');
  if(!left && zero) pad(&s, '0', width - n - neg);
  for(int i= n; i;) ch(&s, num[--i]);
  if(left) pad(&s, ' ', width - n - neg);
 }
 if(cap) out[s.len < cap ? s.len : cap - 1]= 0;
 return (int)s.len;
}
int snprintf(char *restrict out, uz cap, const char *restrict format, ...) {
 vlist args;
 vstart(args, format);
 const int n= vsnprintf(out, cap, format, args);
 vend(args);
 return n;
}
int sprintf(char *restrict out, const char *restrict format, ...) {
 vlist args;
 vstart(args, format);
 const int n= vsnprintf(out, uzmax, format, args);
 vend(args);
 return n;
}
double strtod(const char *restrict text, char **restrict end) {
 const char *p= text + (*text == '-');
 u64 mant= 0;
 int digits= 0, exp= 0, frac= 0;
 for(; (*p >= '0' && *p <= '9') || *p == '.'; ++p)
  if(*p == '.') frac= 1;
  else if(digits < 19 && (mant || *p != '0')) mant= mant * 10 + (u64)(*p - '0'), ++digits, exp-= frac;
  else if(mant && !frac) ++exp;
  else if(!mant && frac) --exp;
 if(*p == 'e' || *p == 'E') {
  const int minus= *++p == '-';
  int power= 0;
  for(p+= minus || *p == '+'; *p >= '0' && *p <= '9'; ++p) power= power * 10 + *p - '0';
  exp+= minus ? -power : power;
 }
 if(end) *end= (char *)(uptr)p;
 const double value= scale10((double)mant, exp);
 return *text == '-' ? -value : value;
}
static void swap(char *a, char *b, uz size) {
 for(uz i= 0; i < size; i+= 8) {
  u64 t;
  memcpy(&t, a + i, 8), memcpy(a + i, b + i, 8), memcpy(b + i, &t, 8);
 }
}
static void sift(char *items, uz at, uz count, uz size, int (*cmp)(const void *, const void *)) {
 for(uz child; (child= at * 2 + 1) < count; at= child) {
  if(child + 1 < count && cmp(items + child * size, items + (child + 1) * size) < 0) ++child;
  if(cmp(items + at * size, items + child * size) >= 0) break;
  swap(items + at * size, items + child * size, size);
 }
}
void qsort(void *base, uz count, uz size, int (*cmp)(const void *, const void *)) {
 char *items= base;
 for(uz root= count / 2; root--;) sift(items, root, count, size, cmp);
 for(uz last= count; last-- > 1;) swap(items, items + last * size, size), sift(items, 0, last, size, cmp);
}
int strncmp(const char *a, const char *b, uz n) {
 for(uz i= 0; i < n; ++i)
  if(a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
 return 0;
}
char *strstr(const char *text, const char *word) {
 const uz n= strlen(word);
 for(const char *p= text; (p= memchr(p, *word, strlen(p))) && strlen(p) >= n; ++p)
  if(!memcmp(p, word, n)) return (char *)(uptr)p;
 return nullptr;
}
static uz span(const char *text, const char *set, int want) {
 uz i= 0;
 while(text[i] && (strchr(set, text[i]) != nullptr) == want) ++i;
 return i;
}
uz strspn(const char *text, const char *set) { return span(text, set, 1); }
uz strcspn(const char *text, const char *set) { return span(text, set, 0); }
