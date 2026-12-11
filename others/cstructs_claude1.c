/*
 * cstructs.c - preprocessador de "structs com metodos" para C puro.
 *
 * Uso:  cstructs [entrada.c [saida.c]]      (sem args: stdin -> stdout)
 *
 * Passo 1: funcoes definidas dentro de uma struct viram funcoes livres
 *          chamadas _<struct>_<metodo>, emitidas logo apos a struct.
 * Passo 2: chamadas  x.metodo(...)  /  x->metodo(...)  viram
 *          _<struct>_<metodo>(&x, ...)  /  _<struct>_<metodo>(x, ...)
 *          (se x ja for ponteiro, passa x; se for valor, passa &x).
 *
 * O primeiro parametro (self) e explicito na definicao do metodo e
 * implicito na chamada.
 *
 * Limitacoes: o tipo das variaveis e rastreado de forma simples (sem
 * escopo, a ultima declaracao vence) e so funciona com declaracoes do tipo
 * "struct T x", "struct T *x", "T x" (T = typedef da struct).
 * Expressoes como f()->metodo() nao sao suportadas.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>

/* ---------- utilidades ---------- */

static void die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("cstructs: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(1);
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n);
	if (!p)
		die("sem memoria");
	return p;
}

static char *dupn(const char *s, size_t n)
{
	char *r = xrealloc(NULL, n + 1);
	memcpy(r, s, n);
	r[n] = 0;
	return r;
}

#define PUSH(arr, n, cap, item)                                              \
	do {                                                                 \
		if ((n) == (cap)) {                                          \
			(cap) = (cap) ? (cap) * 2 : 8;                       \
			(arr) = xrealloc((arr), (cap) * sizeof *(arr));      \
		}                                                            \
		(arr)[(n)++] = (item);                                       \
	} while (0)

typedef struct {
	char *p;
	size_t len, cap;
} sb_t;

static void sb_init(sb_t *b)
{
	b->cap = 64;
	b->len = 0;
	b->p = xrealloc(NULL, b->cap);
	b->p[0] = 0;
}

static void sb_putn(sb_t *b, const char *s, size_t n)
{
	while (b->len + n + 1 > b->cap)
		b->cap *= 2;
	b->p = xrealloc(b->p, b->cap);
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
}

static void sb_puts(sb_t *b, const char *s) { sb_putn(b, s, strlen(s)); }
static void sb_putc(sb_t *b, char c) { sb_putn(b, &c, 1); }

static int is_idstart(int c) { return isalpha(c) || c == '_'; }
static int is_id(int c) { return isalnum(c) || c == '_'; }

static size_t skip_ws(const char *s, size_t i)
{
	while (s[i] && isspace((unsigned char)s[i]))
		i++;
	return i;
}

static int is_bol(const char *s, size_t i)
{
	while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t'))
		i--;
	return i == 0 || s[i - 1] == '\n';
}

/* Se em s[i] comeca comentario, string, char ou linha de preprocessador,
 * retorna o indice logo apos; senao retorna i. */
static size_t skip_lex(const char *s, size_t i)
{
	if (s[i] == '/' && s[i + 1] == '/') {
		while (s[i] && s[i] != '\n')
			i++;
		return i;
	}
	if (s[i] == '/' && s[i + 1] == '*') {
		i += 2;
		while (s[i] && !(s[i] == '*' && s[i + 1] == '/'))
			i++;
		return s[i] ? i + 2 : i;
	}
	if (s[i] == '"' || s[i] == '\'') {
		char q = s[i++];
		while (s[i] && s[i] != q) {
			if (s[i] == '\\' && s[i + 1])
				i++;
			i++;
		}
		return s[i] ? i + 1 : i;
	}
	if (s[i] == '#' && is_bol(s, i)) {
		while (s[i] && s[i] != '\n') {
			if (s[i] == '\\' && s[i + 1])
				i++;
			i++;
		}
		return i;
	}
	return i;
}

/* s[i] == o; retorna o indice logo apos o delimitador que fecha. */
static size_t match_pair(const char *s, size_t i, char o, char c)
{
	int d = 0;
	while (s[i]) {
		size_t r = skip_lex(s, i);
		if (r != i) {
			i = r;
			continue;
		}
		if (s[i] == o)
			d++;
		else if (s[i] == c && --d == 0)
			return i + 1;
		i++;
	}
	die("'%c' sem o '%c' correspondente", o, c);
	return 0;
}

static int ends_with_word(const sb_t *b, const char *w)
{
	size_t e = b->len, l = strlen(w);
	while (e > 0 && isspace((unsigned char)b->p[e - 1]))
		e--;
	if (e < l || memcmp(b->p + e - l, w, l))
		return 0;
	return e == l || !is_id(b->p[e - l - 1]);
}

/* ---------- tabelas ---------- */

typedef struct { char *tname, *canon; } type_t;
typedef struct { char *canon, *name; } mname_t;
typedef struct { char *name, *canon; int ptr; } var_t;

static type_t *types;   static size_t ntypes, ctypes;
static mname_t *mnames; static size_t nmnames, cmnames;
static var_t *vars;     static size_t nvars, cvars;

static const char *lookup_type(const char *name)
{
	for (size_t i = 0; i < ntypes; i++)
		if (!strcmp(types[i].tname, name))
			return types[i].canon;
	return NULL;
}

static int is_method(const char *canon, const char *name)
{
	for (size_t i = 0; i < nmnames; i++)
		if (!strcmp(mnames[i].canon, canon) && !strcmp(mnames[i].name, name))
			return 1;
	return 0;
}

static var_t *lookup_var(const char *name)
{
	for (size_t i = nvars; i-- > 0;)
		if (!strcmp(vars[i].name, name))
			return &vars[i];
	return NULL;
}

/* ---------- passo 1: extrair metodos das structs ---------- */

typedef struct { char *prefix, *name, *params, *body; } method_t;

static int is_method_header(const char *h, size_t n)
{
	while (n > 0 && isspace((unsigned char)h[n - 1]))
		n--;
	return n > 0 && h[n - 1] == ')' && memchr(h, '(', n);
}

static method_t parse_method(const char *s, size_t ms, size_t q, size_t after)
{
	method_t m;
	size_t lp = ms;
	while (lp < q && s[lp] != '(') {
		size_t r = skip_lex(s, lp);
		lp = (r != lp) ? r : lp + 1;
	}
	size_t ne = lp, ns, pe = match_pair(s, lp, '(', ')');
	while (ne > ms && isspace((unsigned char)s[ne - 1]))
		ne--;
	ns = ne;
	while (ns > ms && is_id(s[ns - 1]))
		ns--;
	if (ns == ne)
		die("metodo sem nome");
	size_t ps = skip_ws(s, ms), pend = ns;
	while (pend > ps && isspace((unsigned char)s[pend - 1]))
		pend--;
	m.name = dupn(s + ns, ne - ns);
	m.prefix = dupn(s + ps, pend > ps ? pend - ps : 0);
	m.params = dupn(s + lp, pe - lp);
	m.body = dupn(s + q, after - q);
	return m;
}

static size_t do_struct(const char *s, size_t i, size_t k, sb_t *out)
{
	size_t p = skip_ws(s, k);
	char *tag = NULL;

	if (is_idstart(s[p])) {
		size_t e = p;
		while (is_id(s[e]))
			e++;
		tag = dupn(s + p, e - p);
		p = skip_ws(s, e);
	}
	if (s[p] != '{') { /* so uma referencia a struct, nao uma definicao */
		free(tag);
		sb_putn(out, s + i, k - i);
		return k;
	}

	int is_td = ends_with_word(out, "typedef");
	size_t bend = match_pair(s, p, '{', '}');
	size_t end = bend - 1, q = p + 1, ms = q;
	int paren = 0;
	sb_t fields;
	method_t *ms_v = NULL;
	size_t nm = 0, cm = 0;

	sb_init(&fields);
	while (q < end) {
		size_t r = skip_lex(s, q);
		if (r != q) {
			q = r;
			continue;
		}
		char c = s[q];
		if (c == '(') {
			paren++;
		} else if (c == ')') {
			paren--;
		} else if (c == ';' && paren == 0) {
			q++;
			sb_putn(&fields, s + ms, q - ms);
			ms = q;
			continue;
		} else if (c == '{' && paren == 0) {
			size_t after = match_pair(s, q, '{', '}');
			if (is_method_header(s + ms, q - ms)) {
				method_t md = parse_method(s, ms, q, after);
				PUSH(ms_v, nm, cm, md);
				ms = after;
			}
			q = after; /* senao: struct/union aninhada, fica no campo */
			continue;
		}
		q++;
	}
	if (ms < end)
		sb_putn(&fields, s + ms, end - ms);

	/* o que vem entre '}' e ';' (variaveis, alias de typedef) */
	size_t t = bend;
	while (s[t] && s[t] != ';') {
		size_t r = skip_lex(s, t);
		t = (r != t) ? r : t + 1;
	}
	char *alias = NULL;
	if (is_td) {
		size_t e = t, b;
		while (e > bend && !is_id(s[e - 1]))
			e--;
		b = e;
		while (b > bend && is_id(s[b - 1]))
			b--;
		if (e > b)
			alias = dupn(s + b, e - b);
	}
	const char *canon = tag ? tag : alias;
	if (nm && !canon)
		die("struct anonima com metodos precisa de nome (tag ou typedef)");

	sb_puts(out, "struct");
	if (tag) {
		sb_putc(out, ' ');
		sb_puts(out, tag);
	}
	sb_puts(out, " {");
	sb_putn(out, fields.p, fields.len);
	sb_putc(out, '}');
	sb_putn(out, s + bend, t - bend);
	sb_putc(out, ';');

	if (nm) {
		type_t ty;
		if (tag) {
			ty.tname = tag; ty.canon = (char *)canon;
			PUSH(types, ntypes, ctypes, ty);
		}
		if (alias) {
			ty.tname = alias; ty.canon = (char *)canon;
			PUSH(types, ntypes, ctypes, ty);
		}
		sb_puts(out, "\n");
		if (nm > 1) { /* prototipos: metodos podem chamar uns aos outros */
			for (size_t j = 0; j < nm; j++) {
				sb_puts(out, "\n");
				sb_puts(out, ms_v[j].prefix);
				sb_puts(out, " _");
				sb_puts(out, canon);
				sb_putc(out, '_');
				sb_puts(out, ms_v[j].name);
				sb_puts(out, ms_v[j].params);
				sb_putc(out, ';');
			}
			sb_puts(out, "\n");
		}
		for (size_t j = 0; j < nm; j++) {
			mname_t mn = { (char *)canon, ms_v[j].name };
			PUSH(mnames, nmnames, cmnames, mn);
			sb_puts(out, "\n");
			sb_puts(out, ms_v[j].prefix);
			sb_puts(out, " _");
			sb_puts(out, canon);
			sb_putc(out, '_');
			sb_puts(out, ms_v[j].name);
			sb_puts(out, ms_v[j].params);
			sb_putc(out, '\n');
			sb_puts(out, ms_v[j].body);
			sb_putc(out, '\n');
		}
	}
	free(fields.p);
	return s[t] ? t + 1 : t;
}

static char *pass1(const char *s)
{
	sb_t out;
	size_t i = 0;

	sb_init(&out);
	while (s[i]) {
		size_t r = skip_lex(s, i);
		if (r != i) {
			sb_putn(&out, s + i, r - i);
			i = r;
			continue;
		}
		if (is_idstart(s[i]) || isdigit((unsigned char)s[i])) {
			size_t k = i;
			while (is_id(s[k]))
				k++;
			if (k - i == 6 && !memcmp(s + i, "struct", 6))
				i = do_struct(s, i, k, &out);
			else {
				sb_putn(&out, s + i, k - i);
				i = k;
			}
			continue;
		}
		sb_putc(&out, s[i++]);
	}
	return out.p;
}

/* ---------- passo 2: reescrever as chamadas ---------- */

static int after_member_op(const char *s, size_t i)
{
	while (i > 0 && isspace((unsigned char)s[i - 1]))
		i--;
	return i > 0 && (s[i - 1] == '.' || (s[i - 1] == '>' && i > 1 && s[i - 2] == '-'));
}

static char *pass2(const char *s)
{
	sb_t out;
	size_t i = 0;

	sb_init(&out);
	while (s[i]) {
		size_t r = skip_lex(s, i);
		if (r != i) {
			sb_putn(&out, s + i, r - i);
			i = r;
			continue;
		}
		if (!is_idstart(s[i]) && !isdigit((unsigned char)s[i])) {
			sb_putc(&out, s[i++]);
			continue;
		}
		size_t k = i;
		while (is_id(s[k]))
			k++;

		if (is_idstart(s[i]) && !after_member_op(s, i)) {
			char *id = dupn(s + i, k - i);
			const char *canon = lookup_type(id);
			var_t *v = canon ? NULL : lookup_var(id);

			if (canon) { /* "T *x" -> registra x */
				size_t p = skip_ws(s, k);
				int ptr = 0;
				while (s[p] == '*') {
					ptr++;
					p = skip_ws(s, p + 1);
				}
				if (is_idstart(s[p])) {
					size_t e = p;
					while (is_id(s[e]))
						e++;
					var_t nv = { dupn(s + p, e - p), (char *)canon, ptr > 0 };
					PUSH(vars, nvars, cvars, nv);
				}
			} else if (v) { /* "x.m(" ou "x->m(" */
				size_t p = skip_ws(s, k), p2 = 0;
				if (s[p] == '.')
					p2 = p + 1;
				else if (s[p] == '-' && s[p + 1] == '>')
					p2 = p + 2;
				if (p2) {
					p2 = skip_ws(s, p2);
					if (is_idstart(s[p2])) {
						size_t e = p2;
						while (is_id(s[e]))
							e++;
						size_t lp = skip_ws(s, e);
						char *m = dupn(s + p2, e - p2);
						if (s[lp] == '(' && is_method(v->canon, m)) {
							size_t a = skip_ws(s, lp + 1);
							sb_putc(&out, '_');
							sb_puts(&out, v->canon);
							sb_putc(&out, '_');
							sb_puts(&out, m);
							sb_putc(&out, '(');
							if (!v->ptr)
								sb_putc(&out, '&');
							sb_puts(&out, id);
							if (s[a] != ')')
								sb_puts(&out, ", ");
							i = a;
							free(m);
							free(id);
							continue;
						}
						free(m);
					}
				}
			}
			free(id);
		}
		sb_putn(&out, s + i, k - i);
		i = k;
	}
	return out.p;
}

/* ---------- main ---------- */

static char *read_all(FILE *f)
{
	size_t len = 0, cap = 4096, n;
	char *buf = xrealloc(NULL, cap);

	while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
		len += n;
		if (len + 1 >= cap) {
			cap *= 2;
			buf = xrealloc(buf, cap);
		}
	}
	buf[len] = 0;
	return buf;
}

int main(int argc, char **argv)
{
	FILE *in = stdin, *outf = stdout;

	if (argc > 1 && strcmp(argv[1], "-") && !(in = fopen(argv[1], "rb")))
		die("nao consegui abrir '%s'", argv[1]);
	if (argc > 2 && !(outf = fopen(argv[2], "wb")))
		die("nao consegui criar '%s'", argv[2]);

	char *src = read_all(in);
	char *p1 = pass1(src);
	char *p2 = pass2(p1);

	fputs(p2, outf);
	if (outf != stdout)
		fclose(outf);
	return 0;
}
