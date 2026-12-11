/*
 * cstructs.c - preprocessador de "structs com metodos" para C puro.
 *
 * Uso:  cstructs [-Idir]... [-H] [-o dir] [entrada [saida]]   (sem args: stdin
 * -> stdout)
 *
 * Com -o dir, os headers (#include "x.h") seguidos tambem sao processados e
 * gravados em dir/x.h; a entrada vai para dir/<nome dela> se saida nao for
 * dada. Assim so e preciso rodar nos .c.
 *
 * Multiplos arquivos: `#include "x.h"` (aspas) e seguido, procurando na pasta
 * do arquivo e nos -I. Assim structs com metodos podem viver em .h e ser
 * usadas em qualquer .c. Rode o cstructs em cada .h e .c; em .h (ou com -H)
 * os metodos saem como `static inline`, entao nao ha definicao duplicada.
 *
 * Passo 1: funcoes definidas dentro de uma struct viram funcoes livres
 *          _<struct>_<metodo>, emitidas logo apos a struct (com prototipos
 *          quando ha mais de um metodo). O primeiro parametro (self) e
 *          explicito na definicao e implicito na chamada.
 *          `typedef struct {..} nome;` ganha a tag `nome` automaticamente.
 *
 *          Tambem aceita o estilo C++: declare `void run();` dentro da struct
 *          (no .h) e defina fora, em qualquer .c:
 *              void car_t.run(struct car_t *self) { ... }
 *          Se o 1o parametro nao for o self, `struct T *self` e inserido.
 *
 * Passo 2: chamadas  <expr>.m(...)  /  <expr>->m(...)  viram
 *          _<struct>_m(&<expr>, ...)  /  _<struct>_m(<expr>, ...)
 *
 *          Um analisador de tipos leve acompanha:
 *            - escopos de bloco, parametros, for(...) e shadowing
 *            - declaracoes completas: qualificadores, varios declaradores
 *              (struct T a, *b, c[4];), arrays, ponteiros, inicializadores
 *            - typedefs (de struct, de ponteiro, de typedef)
 *            - campos do tipo struct (a.b.run(), self->next->run())
 *            - retorno de funcoes e metodos (f()->run(), c.clone()->run())
 *            - arrays (arr[i].run()), casts ((struct T *)p)->run(),
 *              (*p).run(), (&c)->run()
 *
 * Limitacoes restantes: structs com metodos precisam estar no escopo de
 * arquivo; corpos de #define nao sao reescritos; includes <...> nao sao
 * seguidos (tipos de la sao desconhecidos).
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define INF ((size_t)-1)

/* ---------- utilidades ---------- */

static void
die (const char *fmt, ...)
{
    va_list ap;
    va_start (ap, fmt);
    fputs ("cstructs: ", stderr);
    vfprintf (stderr, fmt, ap);
    fputc ('\n', stderr);
    va_end (ap);
    exit (1);
}

static void *
xrealloc (void *p, size_t n)
{
    p = realloc (p, n);
    if (!p)
        die ("sem memoria");
    return p;
}

static char *
dupn (const char *s, size_t n)
{
    char *r = xrealloc (NULL, n + 1);
    memcpy (r, s, n);
    r[n] = 0;
    return r;
}

#define PUSH(arr, n, cap, item)                                               \
    do                                                                        \
    {                                                                         \
        if ((n) == (cap))                                                     \
        {                                                                     \
            (cap) = (cap) ? (cap) * 2 : 8;                                    \
            (arr) = xrealloc ((arr), (cap) * sizeof *(arr));                  \
        }                                                                     \
        (arr)[(n)++] = (item);                                                \
    } while (0)

typedef struct
{
    char *p;
    size_t len, cap;
} sb_t;

static void
sb_init (sb_t *b)
{
    b->cap = 64;
    b->len = 0;
    b->p = xrealloc (NULL, b->cap);
    b->p[0] = 0;
}

static void
sb_putn (sb_t *b, const char *s, size_t n)
{
    while (b->len + n + 1 > b->cap)
        b->cap *= 2;
    b->p = xrealloc (b->p, b->cap);
    memcpy (b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void
sb_puts (sb_t *b, const char *s)
{
    sb_putn (b, s, strlen (s));
}
static void
sb_putc (sb_t *b, char c)
{
    sb_putn (b, &c, 1);
}

static int
is_idstart (int c)
{
    return isalpha (c) || c == '_';
}
static int
is_id (int c)
{
    return isalnum (c) || c == '_';
}

static size_t
skipw (const char *s, size_t p, size_t end)
{
    while (p < end && s[p] && isspace ((unsigned char)s[p]))
        p++;
    return p;
}

static size_t
skip_ws (const char *s, size_t i)
{
    return skipw (s, i, INF);
}

static int
is_bol (const char *s, size_t i)
{
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t'))
        i--;
    return i == 0 || s[i - 1] == '\n';
}

/* Se em s[i] comeca comentario, string, char ou linha de preprocessador,
 * retorna o indice logo apos; senao retorna i. */
static size_t
skip_lex (const char *s, size_t i)
{
    if (s[i] == '/' && s[i + 1] == '/')
    {
        while (s[i] && s[i] != '\n')
            i++;
        return i;
    }
    if (s[i] == '/' && s[i + 1] == '*')
    {
        i += 2;
        while (s[i] && !(s[i] == '*' && s[i + 1] == '/'))
            i++;
        return s[i] ? i + 2 : i;
    }
    if (s[i] == '"' || s[i] == '\'')
    {
        char q = s[i++];
        while (s[i] && s[i] != q)
        {
            if (s[i] == '\\' && s[i + 1])
                i++;
            i++;
        }
        return s[i] ? i + 1 : i;
    }
    if (s[i] == '#' && is_bol (s, i))
    {
        while (s[i] && s[i] != '\n')
        {
            if (s[i] == '\\' && s[i + 1])
                i++;
            i++;
        }
        return i;
    }
    return i;
}

/* s[i] == o; retorna o indice logo apos o delimitador que fecha. */
static size_t
match_pair (const char *s, size_t i, char o, char c)
{
    int d = 0;
    while (s[i])
    {
        size_t r = skip_lex (s, i);
        if (r != i)
        {
            i = r;
            continue;
        }
        if (s[i] == o)
            d++;
        else if (s[i] == c && --d == 0)
            return i + 1;
        i++;
    }
    die ("'%c' sem o '%c' correspondente", o, c);
    return 0;
}

static size_t
match_any (const char *s, size_t i)
{
    char c = s[i];
    return match_pair (s, i, c, c == '(' ? ')' : c == '[' ? ']' : '}');
}

static int
in_list (const char *w, size_t n, const char *const *l)
{
    for (; *l; l++)
        if (strlen (*l) == n && !memcmp (*l, w, n))
            return 1;
    return 0;
}

static int
word_is (const char *w, size_t n, const char *lit)
{
    return strlen (lit) == n && !memcmp (w, lit, n);
}

static const char *const k_qual[]
    = { "const",         "volatile", "restrict",      "__restrict",
        "static",        "extern",   "register",      "auto",
        "inline",        "__inline", "_Thread_local", "_Noreturn",
        "__extension__", NULL };
static const char *const k_base[]
    = { "int",   "char",   "short", "long",  "unsigned", "signed",
        "float", "double", "void",  "_Bool", "_Complex", NULL };
static const char *const k_stmt[]
    = { "return",   "goto",   "case",   "default", "break",
        "continue", "sizeof", "typeof", "else",    "do",
        "if",       "for",    "while",  "switch",  NULL };
static const char *const k_std[]
    = { "size_t",   "ssize_t",   "ptrdiff_t", "intptr_t", "uintptr_t",
        "intmax_t", "uintmax_t", "int8_t",    "int16_t",  "int32_t",
        "int64_t",  "uint8_t",   "uint16_t",  "uint32_t", "uint64_t",
        "FILE",     "va_list",   "bool",      "wchar_t",  "off_t",
        "time_t",   "clock_t",   "pid_t",     NULL };

static size_t
skip_quals (const char *s, size_t p, size_t end)
{
    for (;;)
    {
        size_t k;
        p = skipw (s, p, end);
        if (p >= end || !is_idstart (s[p]))
            return p;
        for (k = p; is_id (s[k]); k++)
            ;
        if (word_is (s + p, k - p, "const")
            || word_is (s + p, k - p, "volatile")
            || word_is (s + p, k - p, "restrict")
            || word_is (s + p, k - p, "__restrict"))
            p = k;
        else
            return p;
    }
}

/* ---------- tipos e tabelas ---------- */

typedef struct
{
    const char *canon;
    int ptr;
} ty_t; /* canon NULL = ? */
static const ty_t TY_UNK = { NULL, 0 };

typedef struct
{
    char *name;
    ty_t t;
} ent_t;
typedef struct
{
    char *owner, *name;
    ty_t t;
} field_t;
typedef struct
{
    char *canon, *name;
    char *ret; /* tipo de retorno declarado na struct (ou NULL) */
} mname_t;

static ent_t *types, *vars, *fns;
static size_t ntypes, ctypes, nvars, cvars, nfns, cfns;
static field_t *fields;
static size_t nfields, cfields;
static mname_t *mnames;
static size_t nmnames, cmnames;
static size_t *scopes;
static size_t nscopes, cscopes;
static long pend = -1; /* inicio de escopo reservado p/ o proximo '{' */
static int depth;      /* profundidade de chaves */
static int anon_n;

static void
add_ent (ent_t **a, size_t *n, size_t *c, const char *name, size_t len, ty_t t)
{
    ent_t e = { dupn (name, len), t };
    PUSH (*a, *n, *c, e);
}

static ent_t *
find_ent (ent_t *a, size_t n, const char *name, size_t len)
{
    while (n-- > 0)
        if (strlen (a[n].name) == len && !memcmp (a[n].name, name, len))
            return &a[n];
    return NULL;
}

static void
reg_field (const char *owner, const char *name, size_t len, ty_t t)
{
    field_t f = { dupn (owner, strlen (owner)), dupn (name, len), t };
    PUSH (fields, nfields, cfields, f);
}

static ty_t
find_field (const char *owner, const char *name, size_t len)
{
    size_t i = nfields;
    while (i-- > 0)
        if (!strcmp (fields[i].owner, owner) && strlen (fields[i].name) == len
            && !memcmp (fields[i].name, name, len))
            return fields[i].t;
    return TY_UNK;
}

static int
is_method (const char *canon, const char *name, size_t len)
{
    for (size_t i = 0; i < nmnames; i++)
        if (!strcmp (mnames[i].canon, canon) && strlen (mnames[i].name) == len
            && !memcmp (mnames[i].name, name, len))
            return 1;
    return 0;
}

/* o texto ja emitido termina num tipo (ex.: "void ")? ignora linhas de
 * preprocessador e comentarios de linha */
static int
out_ends_with_type (const sb_t *o)
{
    size_t n = o->len;
    while (n && isspace ((unsigned char)o->p[n - 1]))
        n--;
    if (!n || !(is_id (o->p[n - 1]) || o->p[n - 1] == '*'))
        return 0;
    size_t b = n;
    while (b && o->p[b - 1] != '\n')
        b--;
    while (b < n && (o->p[b] == ' ' || o->p[b] == '\t'))
        b++;
    if (b < n && (o->p[b] == '#' || (o->p[b] == '/' && o->p[b + 1] == '/')))
        return 0;
    return 1;
}

static const char *
method_ret (const char *canon, const char *name, size_t len)
{
    for (size_t i = 0; i < nmnames; i++)
        if (mnames[i].ret && !strcmp (mnames[i].canon, canon)
            && strlen (mnames[i].name) == len
            && !memcmp (mnames[i].name, name, len))
            return mnames[i].ret;
    return NULL;
}

static void
scope_push (void)
{
    size_t mark = pend >= 0 ? (size_t)pend : nvars;
    pend = -1;
    PUSH (scopes, nscopes, cscopes, mark);
}

static void
scope_pop (void)
{
    if (nscopes > 0)
        nvars = scopes[--nscopes];
}

/* ---------- passo 1: extrair metodos das structs ---------- */

typedef struct
{
    char *prefix, *name, *params, *body;
} method_t;

static int
is_method_header (const char *h, size_t n)
{
    while (n > 0 && isspace ((unsigned char)h[n - 1]))
        n--;
    return n > 0 && h[n - 1] == ')' && memchr (h, '(', n);
}

static method_t
parse_method (const char *s, size_t ms, size_t q, size_t after)
{
    method_t m;
    size_t lp = ms;
    while (lp < q && s[lp] != '(')
    {
        size_t r = skip_lex (s, lp);
        lp = (r != lp) ? r : lp + 1;
    }
    size_t ne = lp, ns, pe = match_pair (s, lp, '(', ')');
    while (ne > ms && isspace ((unsigned char)s[ne - 1]))
        ne--;
    ns = ne;
    while (ns > ms && is_id (s[ns - 1]))
        ns--;
    if (ns == ne)
        die ("metodo sem nome");
    size_t ps = skip_ws (s, ms), pend_ = ns;
    while (pend_ > ps && isspace ((unsigned char)s[pend_ - 1]))
        pend_--;
    m.name = dupn (s + ns, ne - ns);
    m.prefix = dupn (s + ps, pend_ > ps ? pend_ - ps : 0);
    m.params = dupn (s + lp, pe - lp);
    m.body = dupn (s + q, after - q);
    return m;
}

static int
ends_with_word (const sb_t *b, const char *w)
{
    size_t e = b->len, l = strlen (w);
    while (e > 0 && isspace ((unsigned char)b->p[e - 1]))
        e--;
    if (e < l || memcmp (b->p + e - l, w, l))
        return 0;
    return e == l || !is_id (b->p[e - l - 1]);
}

static int header_mode; /* arquivo e um .h: metodos viram static inline */
static char **inc_dirs;
static size_t ninc, cinc; /* -I */
static char **visited;
static size_t nvis, cvis;
static char *cur_dir = "";

static int
has_word (const char *s, const char *w)
{
    size_t l = strlen (w);
    for (const char *p = s; (p = strstr (p, w)); p++)
        if ((p == s || !is_id (p[-1])) && !is_id (p[l]))
            return 1;
    return 0;
}

static int
match_word (const char **pp, const char *w)
{
    const char *p = *pp;
    size_t l = strlen (w);
    while (isspace ((unsigned char)*p))
        p++;
    if (strncmp (p, w, l) || is_id (p[l]))
        return 0;
    *pp = p + l;
    return 1;
}

/* Se o 1o parametro nao for o self (ponteiro p/ a struct), insere
 * `struct canon *self`. Assim `void run();` vira `(struct car_t *self)`. */
static char *
fix_params (const char *params, const char *canon)
{
    size_t n = strlen (params);
    char *inner = dupn (params + 1, n >= 2 ? n - 2 : 0);
    size_t a = 0, b = strlen (inner), c;
    int d = 0, expl;
    sb_t o;

    while (a < b && isspace ((unsigned char)inner[a]))
        a++;
    while (b > a && isspace ((unsigned char)inner[b - 1]))
        b--;
    for (c = a; c < b && !(inner[c] == ',' && d == 0); c++)
    {
        if (inner[c] == '(')
            d++;
        else if (inner[c] == ')')
            d--;
    }
    char *first = dupn (inner + a, c - a);
    const char *p = first;
    expl = has_word (first, "self");
    match_word (&p, "const");
    match_word (&p, "struct");
    if (match_word (&p, canon))
    {
        while (isspace ((unsigned char)*p))
            p++;
        if (*p == '*')
            expl = 1;
    }
    free (first);
    if (expl)
    {
        free (inner);
        return dupn (params, n);
    }
    sb_init (&o);
    sb_puts (&o, "(struct ");
    sb_puts (&o, canon);
    sb_puts (&o, " *self");
    inner[b] = 0;
    if (b > a && strcmp (inner + a, "void"))
    {
        sb_puts (&o, ", ");
        sb_puts (&o, inner + a);
    }
    sb_putc (&o, ')');
    free (inner);
    return o.p;
}

static int
is_method_decl (const char *h, size_t n)
{
    size_t lp = 0;

    while (n > 0 && isspace ((unsigned char)h[n - 1]))
        n--;
    if (n == 0 || h[n - 1] != ')')
        return 0;
    while (lp < n && h[lp] != '(')
    {
        size_t r = skip_lex (h, lp);
        lp = (r != lp) ? r : lp + 1;
    }
    if (lp >= n)
        return 0;
    size_t q = lp, a = lp + 1;
    while (q > 0 && isspace ((unsigned char)h[q - 1]))
        q--;
    if (q == 0 || !is_id (h[q - 1]))
        return 0;
    while (a < n && isspace ((unsigned char)h[a]))
        a++;
    return h[a] != '*';
}

static void
emit_sig (sb_t *out, const method_t *m, const char *canon)
{
    if (header_mode && m->body && !has_word (m->prefix, "static"))
        sb_puts (out, "static inline ");
    sb_puts (out, m->prefix);
    sb_puts (out, " _");
    sb_puts (out, canon);
    sb_putc (out, '_');
    sb_puts (out, m->name);
    sb_puts (out, fix_params (m->params, canon));
}

static size_t
do_struct (const char *s, size_t i, size_t k, sb_t *out)
{
    size_t p = skip_ws (s, k);
    char *tag = NULL;

    if (is_idstart (s[p]))
    {
        size_t e = p;
        while (is_id (s[e]))
            e++;
        tag = dupn (s + p, e - p);
        p = skip_ws (s, e);
    }
    if (s[p] != '{')
    { /* so uma referencia a struct, nao uma definicao */
        free (tag);
        sb_putn (out, s + i, k - i);
        return k;
    }

    int is_td = ends_with_word (out, "typedef");
    size_t bend = match_pair (s, p, '{', '}');
    size_t end = bend - 1, q = p + 1, ms = q;
    int paren = 0;
    sb_t fl;
    method_t *mv = NULL;
    size_t nm = 0, cm = 0;

    sb_init (&fl);
    while (q < end)
    {
        size_t r = skip_lex (s, q);
        if (r != q)
        {
            q = r;
            continue;
        }
        char c = s[q];
        if (c == '(')
        {
            paren++;
        }
        else if (c == ')')
        {
            paren--;
        }
        else if (c == ';' && paren == 0)
        {
            if (is_method_decl (s + ms, q - ms))
            { /* void run(); */
                method_t md = parse_method (s, ms, q, q);
                md.body = NULL;
                PUSH (mv, nm, cm, md);
                q++;
                ms = q;
                continue;
            }
            q++;
            sb_putn (&fl, s + ms, q - ms);
            ms = q;
            continue;
        }
        else if (c == '{' && paren == 0)
        {
            size_t after = match_pair (s, q, '{', '}');
            if (is_method_header (s + ms, q - ms))
            {
                method_t md = parse_method (s, ms, q, after);
                PUSH (mv, nm, cm, md);
                ms = after;
            }
            q = after; /* senao: struct/union aninhada, fica no campo */
            continue;
        }
        q++;
    }
    if (ms < end)
        sb_putn (&fl, s + ms, end - ms);

    /* o que vem entre '}' e ';' (variaveis, alias de typedef) */
    size_t t = bend;
    while (s[t] && s[t] != ';')
    {
        size_t r = skip_lex (s, t);
        t = (r != t) ? r : t + 1;
    }
    if (is_td && !tag)
    { /* typedef struct {..} nome;  ->  struct nome {..} */
        size_t b = bend;
        while (b < t && !is_idstart (s[b]))
            b++;
        size_t e = b;
        while (e < t && is_id (s[e]))
            e++;
        if (e > b)
            tag = dupn (s + b, e - b);
    }
    if (nm && !tag)
        die ("struct anonima com metodos precisa de nome (tag ou typedef)");
    if (nm && depth > 0)
        die ("metodos so podem ser definidos em structs no escopo de arquivo "
             "(struct '%s')",
             tag);

    sb_puts (out, "struct");
    if (tag)
    {
        sb_putc (out, ' ');
        sb_puts (out, tag);
    }
    sb_puts (out, " {");
    sb_putn (out, fl.p, fl.len);
    sb_putc (out, '}');
    sb_putn (out, s + bend, t - bend);
    if (s[t] == ';')
        sb_putc (out, ';');

    if (nm)
    {
        size_t nd = 0;
        for (size_t j = 0; j < nm; j++)
            nd += !mv[j].body;
        sb_putc (out, '\n');
        if (nm > 1 || nd)
        { /* prototipos */
            for (size_t j = 0; j < nm; j++)
            {
                sb_putc (out, '\n');
                emit_sig (out, &mv[j], tag);
                sb_putc (out, ';');
            }
            sb_putc (out, '\n');
        }
        for (size_t j = 0; j < nm; j++)
        {
            mname_t mn = { tag, mv[j].name, mv[j].prefix };
            PUSH (mnames, nmnames, cmnames, mn);
            if (!mv[j].body)
                continue;
            sb_putc (out, '\n');
            emit_sig (out, &mv[j], tag);
            sb_putc (out, '\n');
            sb_puts (out, mv[j].body);
            sb_putc (out, '\n');
        }
    }
    free (fl.p);
    return s[t] ? t + 1 : t;
}

static void include_hook (const char *line, size_t n);

static char *
pass1 (const char *s)
{
    sb_t out;
    size_t i = 0;

    sb_init (&out);
    while (s[i])
    {
        size_t r = skip_lex (s, i);
        if (r != i)
        {
            if (s[i] == '#')
                include_hook (s + i, r - i);
            sb_putn (&out, s + i, r - i);
            i = r;
            continue;
        }
        if (is_idstart (s[i]) || isdigit ((unsigned char)s[i]))
        {
            size_t k = i;
            while (is_id (s[k]))
                k++;
            size_t cl = 0, lp = 0, m0 = k + 1, m1 = m0;
            if (depth == 0 && s[k] == '.' && is_idstart (s[m0]))
            {
                while (is_id (s[m1]))
                    m1++;
                lp = skip_ws (s, m1);
                if (s[lp] == '(')
                {
                    cl = match_pair (s, lp, '(', ')');
                    if (s[skip_ws (s, cl)] != '{')
                        cl = 0;
                }
            }
            size_t sdef = 0; /* struct T.m(...) { }: sem tipo de retorno */
            if (depth == 0 && k - i == 6 && !memcmp (s + i, "struct", 6))
            {
                size_t a = skip_ws (s, k), b = a;
                while (is_id (s[b]))
                    b++;
                if (b > a && s[b] == '.' && is_idstart (s[b + 1]))
                {
                    size_t c = b + 1, d = c;
                    while (is_id (s[d]))
                        d++;
                    size_t l2 = skip_ws (s, d);
                    if (s[l2] == '(')
                    {
                        size_t e = match_pair (s, l2, '(', ')');
                        if (s[skip_ws (s, e)] == '{')
                            sdef = a;
                    }
                }
            }
            if (sdef)
            {
                size_t b = sdef, c, d, l2, e;
                while (is_id (s[b]))
                    b++;
                c = b + 1;
                d = c;
                while (is_id (s[d]))
                    d++;
                l2 = skip_ws (s, d);
                e = match_pair (s, l2, '(', ')');
                ent_t *ty = find_ent (types, ntypes, s + sdef, b - sdef);
                const char *canon = (ty && ty->t.canon)
                                        ? ty->t.canon
                                        : dupn (s + sdef, b - sdef);
                const char *ret = method_ret (canon, s + c, d - c);
                int explicit_ret = out_ends_with_type (&out);
                if (!ret && !explicit_ret)
                    die ("'struct %.*s.%.*s': sem tipo de retorno e o metodo "
                         "nao foi declarado na struct",
                         (int)(b - sdef), s + sdef, (int)(d - c), s + c);
                char *params = dupn (s + l2, e - l2);
                if (!explicit_ret)
                {
                    sb_puts (&out, ret);
                    sb_putc (&out, ' ');
                }
                sb_putc (&out, '_');
                sb_puts (&out, canon);
                sb_putc (&out, '_');
                sb_putn (&out, s + c, d - c);
                sb_puts (&out, fix_params (params, canon));
                i = e;
            }
            else if (k - i == 6 && !memcmp (s + i, "struct", 6))
                i = do_struct (s, i, k, &out);
            else if (cl)
            { /* void car_t.run(...) { ... } */
                ent_t *ty = find_ent (types, ntypes, s + i, k - i);
                const char *canon
                    = (ty && ty->t.canon) ? ty->t.canon : dupn (s + i, k - i);
                char *params = dupn (s + lp, cl - lp);
                mname_t mn = { (char *)canon, dupn (s + m0, m1 - m0), NULL };
                if (!is_method (canon, s + m0, m1 - m0))
                    PUSH (mnames, nmnames, cmnames, mn);
                sb_putc (&out, '_');
                sb_puts (&out, canon);
                sb_putc (&out, '_');
                sb_putn (&out, s + m0, m1 - m0);
                sb_puts (&out, fix_params (params, canon));
                i = cl;
            }
            else
            {
                sb_putn (&out, s + i, k - i);
                i = k;
            }
            continue;
        }
        if (s[i] == '{')
            depth++;
        else if (s[i] == '}')
            depth--;
        sb_putc (&out, s[i++]);
    }
    return out.p;
}

/* ---------- passo 2: analise de tipos e reescrita das chamadas ---------- */

typedef struct
{
    const char *canon;
    int ptr;
    int td;
} spec_t;
enum
{
    SINK_VAR,
    SINK_FIELD
};

static void proc_range (const char *s, size_t i, size_t end, sb_t *out,
                        int paren);
static ty_t parse_unary (const char *s, size_t *pi, size_t end, sb_t *out);

/* "ident [*]* ident" seguido de ; = , [ ( :  -> parece declaracao */
static int
looks_like_decl (const char *s, size_t k, size_t end)
{
    size_t p = skipw (s, k, end);
    int stars = 0;

    while (p < end && s[p] == '*')
    {
        stars++;
        p = skip_quals (s, skipw (s, p + 1, end), end);
    }
    if (p >= end || !is_idstart (s[p]))
        return 0;
    size_t e = p;
    while (is_id (s[e]))
        e++;
    if (in_list (s + p, e - p, k_stmt) || in_list (s + p, e - p, k_qual)
        || in_list (s + p, e - p, k_base))
        return 0;
    p = skipw (s, e, end);
    return p < end && strchr (";=,[(:", s[p]);
}

static void parse_fields (const char *s, size_t p, size_t end,
                          const char *owner);
static void register_declarators (const char *s, size_t p, size_t end,
                                  const spec_t *ds, int mode,
                                  const char *owner, int paren);

static int
parse_declspec (const char *s, size_t *pp, size_t end, int heur, spec_t *ds)
{
    size_t p = *pp;
    int seen = 0;

    ds->canon = NULL;
    ds->ptr = 0;
    ds->td = 0;
    for (;;)
    {
        p = skipw (s, p, end);
        if (p >= end || !is_idstart (s[p]))
            break;
        size_t k = p;
        while (is_id (s[k]))
            k++;
        size_t n = k - p;
        if (word_is (s + p, n, "typedef"))
        {
            ds->td = 1;
            p = k;
            continue;
        }
        if (in_list (s + p, n, k_qual))
        {
            p = k;
            continue;
        }
        if (in_list (s + p, n, k_base))
        {
            seen = 1;
            p = k;
            continue;
        }
        if (seen)
            break;
        int su = word_is (s + p, n, "struct") || word_is (s + p, n, "union");
        if (su || word_is (s + p, n, "enum"))
        {
            size_t q = skipw (s, k, end);
            char *tag = NULL;
            if (q < end && is_idstart (s[q]))
            {
                size_t e = q;
                while (is_id (s[e]))
                    e++;
                tag = dupn (s + q, e - q);
                q = skipw (s, e, end);
            }
            if (q < end && s[q] == '{')
            {
                size_t be = match_pair (s, q, '{', '}');
                if (su)
                {
                    if (!tag)
                    {
                        char buf[32];
                        snprintf (buf, sizeof buf, "__anon%d", ++anon_n);
                        tag = dupn (buf, strlen (buf));
                    }
                    add_ent (&types, &ntypes, &ctypes, tag, strlen (tag),
                             (ty_t){ tag, 0 });
                    parse_fields (s, q + 1, be - 1, tag);
                }
                q = be;
            }
            ds->canon = su ? tag : NULL;
            seen = 1;
            p = q;
            continue;
        }
        ent_t *ty = find_ent (types, ntypes, s + p, n);
        if (ty && !find_ent (vars, nvars, s + p, n))
        {
            ds->canon = ty->t.canon;
            ds->ptr = ty->t.ptr;
            seen = 1;
            p = k;
            continue;
        }
        if (heur && !in_list (s + p, n, k_stmt) && looks_like_decl (s, k, end))
        {
            seen = 1;
            p = k;
            continue;
        }
        break;
    }
    if (!seen)
        return 0;
    *pp = p;
    return 1;
}

static size_t
skip_init (const char *s, size_t p, size_t end)
{
    while (p < end && s[p])
    {
        size_t r = skip_lex (s, p);
        if (r != p)
        {
            p = r;
            continue;
        }
        if (s[p] == '(' || s[p] == '[' || s[p] == '{')
            p = match_any (s, p);
        else if (s[p] == ',' || s[p] == ';' || s[p] == ')')
            break;
        else
            p++;
    }
    return p;
}

static void
register_declarators (const char *s, size_t p, size_t end, const spec_t *ds,
                      int mode, const char *owner, int paren)
{
    for (;;)
    {
        int ptr = ds->ptr, fnptr = 0, isfn = 0, fnlvl = 0;
        size_t ns = 0, ne = 0;

        p = skipw (s, p, end);
        while (p < end && s[p] == '*')
        {
            ptr++;
            p = skip_quals (s, skipw (s, p + 1, end), end);
        }
        if (p < end && s[p] == '(')
        { /* (*fp)(...) */
            size_t c = match_pair (s, p, '(', ')'), q = p + 1;
            while (q < c - 1)
            {
                if (is_idstart (s[q]))
                {
                    ns = q;
                    while (is_id (s[q]))
                        q++;
                    ne = q;
                }
                else
                    q++;
            }
            fnptr = 1;
            p = c;
        }
        else if (p < end && is_idstart (s[p]))
        {
            ns = p;
            while (is_id (s[p]))
                p++;
            ne = p;
        }
        else
            break;
        for (;;)
        {
            p = skipw (s, p, end);
            if (p < end && s[p] == '[')
            {
                ptr++;
                p = match_pair (s, p, '[', ']');
            }
            else if (p < end && s[p] == '(')
            {
                if (!isfn)
                    fnlvl = ptr;
                isfn = 1;
                p = match_pair (s, p, '(', ')');
            }
            else
                break;
        }
        if (ne > ns)
        {
            ty_t t = { ds->canon, ptr };
            if (fnptr)
                t = TY_UNK;
            if (mode == SINK_FIELD)
                reg_field (owner, s + ns, ne - ns, t);
            else if (ds->td)
                add_ent (&types, &ntypes, &ctypes, s + ns, ne - ns,
                         isfn ? TY_UNK : t);
            else if (isfn && !fnptr)
                add_ent (&fns, &nfns, &cfns, s + ns, ne - ns,
                         (ty_t){ ds->canon, fnlvl });
            else
                add_ent (&vars, &nvars, &cvars, s + ns, ne - ns, t);
        }
        p = skipw (s, p, end);
        if (p < end && s[p] == ':')
            p = skip_init (s, p + 1, end);
        if (p < end && s[p] == '=')
            p = skip_init (s, p + 1, end);
        p = skipw (s, p, end);
        if (!paren && p < end && s[p] == ',')
        {
            p++;
            continue;
        }
        break;
    }
}

static void
parse_fields (const char *s, size_t p, size_t end, const char *owner)
{
    while (p < end)
    {
        p = skipw (s, p, end);
        size_t r = skip_lex (s, p);
        if (r != p)
        {
            p = r;
            continue;
        }
        if (p >= end)
            break;
        spec_t ds;
        size_t q = p;
        if (parse_declspec (s, &q, end, 1, &ds))
        {
            register_declarators (s, q, end, &ds, SINK_FIELD, owner, 0);
            p = q;
        }
        while (p < end && s[p] != ';')
        {
            size_t r2 = skip_lex (s, p);
            if (r2 != p)
                p = r2;
            else if (s[p] == '{' || s[p] == '(' || s[p] == '[')
                p = match_any (s, p);
            else
                p++;
        }
        if (p < end)
            p++;
    }
}

static int
try_decl (const char *s, size_t i, size_t end, int paren, size_t *after)
{
    spec_t ds;
    size_t p = i;

    if (!parse_declspec (s, &p, end, !paren, &ds))
        return 0;
    *after = p;
    register_declarators (s, p, end, &ds, SINK_VAR, NULL, paren);
    return 1;
}

/* '(' ... ')' de if/for/while/switch, chamadas e parametros de funcao */
static void
proc_paren (const char *s, size_t *pj, sb_t *out)
{
    size_t j = *pj, close = match_pair (s, j, '(', ')');
    size_t mark = nvars;

    sb_putc (out, '(');
    proc_range (s, j + 1, close - 1, out, 1);
    sb_putc (out, ')');
    if (s[skip_ws (s, close)] == '{')
        pend = (long)mark;
    else if (depth == 0)
        nvars = mark; /* parametros de prototipo */
    *pj = close;
}

/* sufixos: [..]  (..)  .campo  ->campo  .metodo(..)  ++ -- */
static ty_t
chain (const char *s, size_t *pi, size_t end, sb_t *cur, ty_t t, int is_fn)
{
    size_t i = *pi;

    for (;;)
    {
        size_t j = skipw (s, i, end);
        if (j >= end)
            break;
        char c = s[j];
        if (c == '[')
        {
            size_t cl = match_pair (s, j, '[', ']');
            sb_putn (cur, s + i, j - i);
            sb_putc (cur, '[');
            proc_range (s, j + 1, cl - 1, cur, 1);
            sb_putc (cur, ']');
            i = cl;
            if (t.canon)
            {
                if (t.ptr > 0)
                    t.ptr--;
                else
                    t = TY_UNK;
            }
            is_fn = 0;
        }
        else if (c == '(')
        {
            size_t jj = j;
            sb_putn (cur, s + i, j - i);
            proc_paren (s, &jj, cur);
            i = jj;
            if (!is_fn)
                t = TY_UNK;
            is_fn = 0;
        }
        else if ((c == '.' && s[j + 1] != '.'
                  && !isdigit ((unsigned char)s[j + 1]))
                 || (c == '-' && s[j + 1] == '>'))
        {
            size_t k = skipw (s, j + (c == '-' ? 2 : 1), end);
            if (k >= end || !is_idstart (s[k]))
                break;
            size_t e2 = k;
            while (is_id (s[e2]))
                e2++;
            size_t l = skipw (s, e2, end);
            if (l < end && s[l] == '(' && t.canon
                && is_method (t.canon, s + k, e2 - k))
            {
                size_t cl = match_pair (s, l, '(', ')');
                size_t a = skipw (s, l + 1, cl - 1);
                sb_t nw, fname;
                sb_init (&nw);
                sb_init (&fname);
                sb_putc (&fname, '_');
                sb_puts (&fname, t.canon);
                sb_putc (&fname, '_');
                sb_putn (&fname, s + k, e2 - k);
                sb_puts (&nw, fname.p);
                sb_putc (&nw, '(');
                if (t.ptr == 0)
                    sb_putc (&nw, '&');
                sb_putn (&nw, cur->p, cur->len);
                if (a < cl - 1)
                {
                    sb_puts (&nw, ", ");
                    proc_range (s, a, cl - 1, &nw, 1);
                }
                sb_putc (&nw, ')');
                cur->len = 0;
                cur->p[0] = 0;
                sb_putn (cur, nw.p, nw.len);
                ent_t *f = find_ent (fns, nfns, fname.p, fname.len);
                t = f ? f->t : TY_UNK;
                i = cl;
                free (nw.p);
                free (fname.p);
            }
            else
            {
                sb_putn (cur, s + i, e2 - i);
                t = t.canon ? find_field (t.canon, s + k, e2 - k) : TY_UNK;
                i = e2;
            }
            is_fn = 0;
        }
        else if ((c == '+' || c == '-') && s[j + 1] == c)
        {
            sb_putn (cur, s + i, j + 2 - i);
            i = j + 2;
        }
        else
            break;
    }
    *pi = i;
    return t;
}

static ty_t
parse_unary (const char *s, size_t *pi, size_t end, sb_t *out)
{
    size_t i = skipw (s, *pi, end);
    ty_t t = TY_UNK;
    sb_t cur;
    int is_fn = 0;
    char c;

    sb_putn (out, s + *pi, i - *pi);
    *pi = i;
    if (i >= end)
        return t;
    c = s[i];

    if (c == '*' || (c == '&' && s[i + 1] != '&'))
    {
        sb_putc (out, c);
        i++;
        t = parse_unary (s, &i, end, out);
        *pi = i;
        if (t.canon)
        {
            t.ptr += (c == '&') ? 1 : -1;
            if (t.ptr < 0)
                t = TY_UNK;
        }
        return t;
    }
    if (c == '!' || c == '~' || c == '-' || c == '+')
    {
        sb_putc (out, c);
        i++;
        if ((c == '-' || c == '+') && s[i] == c)
        {
            sb_putc (out, c);
            i++;
        }
        parse_unary (s, &i, end, out);
        *pi = i;
        return TY_UNK;
    }

    sb_init (&cur);
    if (c == '(')
    {
        size_t close = match_pair (s, i, '(', ')'), p = i + 1, ie = close - 1;
        spec_t ds;

        if (parse_declspec (s, &p, ie, 0, &ds))
        { /* cast? */
            p = skipw (s, p, ie);
            while (p < ie && s[p] == '*')
            {
                ds.ptr++;
                p = skip_quals (s, skipw (s, p + 1, ie), ie);
            }
            p = skipw (s, p, ie);
            if (p >= ie)
            {
                sb_putn (out, s + i, close - i);
                i = close;
                t.canon = ds.canon;
                t.ptr = ds.ptr;
                size_t q = skipw (s, i, end);
                if (q < end && (is_id (s[q]) || strchr ("(*&!~-+", s[q])))
                    parse_unary (s, &i, end, out);
                *pi = i;
                free (cur.p);
                return t;
            }
        }
        /* (expressao) */
        size_t q = i + 1;
        sb_putc (&cur, '(');
        t = parse_unary (s, &q, ie, &cur);
        if (skipw (s, q, ie) >= ie)
            sb_putn (&cur, s + q, ie - q);
        else
        {
            proc_range (s, q, ie, &cur, 1);
            t = TY_UNK;
        }
        sb_putc (&cur, ')');
        i = close;
    }
    else if (is_idstart (c))
    {
        size_t k = i;
        while (is_id (s[k]))
            k++;
        sb_putn (&cur, s + i, k - i);
        ent_t *v = find_ent (vars, nvars, s + i, k - i);
        if (v)
            t = v->t;
        else if ((v = find_ent (fns, nfns, s + i, k - i)))
        {
            t = v->t;
            is_fn = 1;
        }
        i = k;
    }
    else
    {
        size_t r = skip_lex (s, i);
        if (r == i)
        {
            r = i + 1;
            if (isdigit ((unsigned char)c))
                while (is_id (s[r]) || s[r] == '.')
                    r++;
        }
        sb_putn (out, s + i, r - i);
        *pi = r;
        free (cur.p);
        return TY_UNK;
    }

    t = chain (s, &i, end, &cur, t, is_fn);
    sb_putn (out, cur.p, cur.len);
    free (cur.p);
    *pi = i;
    return t;
}

/* ---------- #include "..." : aprende tipos/metodos de outros arquivos
 * ---------- */

static char *read_all (FILE *f);

static char *
join_path (const char *dir, const char *name, size_t len)
{
    size_t dl = strlen (dir);
    char *r = xrealloc (NULL, dl + len + 2);
    if (dl)
    {
        memcpy (r, dir, dl);
        r[dl++] = '/';
    }
    memcpy (r + dl, name, len);
    r[dl + len] = 0;
    return r;
}

static char *
dir_of (const char *path)
{
    const char *sl = strrchr (path, '/');
    return sl ? dupn (path, (size_t)(sl - path)) : dupn ("", 0);
}

static int
was_visited (const char *path)
{
    for (size_t i = 0; i < nvis; i++)
        if (!strcmp (visited[i], path))
            return 1;
    return 0;
}

static void
mark_visited (const char *path)
{
    char *p = dupn (path, strlen (path));
    PUSH (visited, nvis, cvis, p);
}


/* ---------- saida de headers (-o dir) ---------- */

static const char *out_dir;   /* -o: pasta onde saem o arquivo e os headers */
static const char *self_exe;  /* argv[0], para reexecutar nos headers */
static char *emit_chain = NULL;    /* caminhos em processamento (guarda de ciclos) */
static char *emitted[1024];
static int nemitted;

static void
mkdir_p (const char *dir)
{
    char *t = strdup (dir);
    if (!t)
        return;
    for (char *p = t + 1; *p; p++)
        if (*p == '/')
        {
            *p = 0;
            mkdir (t, 0777);
            *p = '/';
        }
    if (*t)
        mkdir (t, 0777);
    free (t);
}

static char *
chain_key (const char *path)
{
    char *rp = realpath (path, NULL);
    const char *s = rp ? rp : path;
    char *k = malloc (strlen (s) + 3);
    if (k)
        sprintf (k, "\n%s\n", s);
    free (rp);
    return k;
}

static void
chain_init (const char *inpath)
{
    const char *e = getenv ("CSTRUCTS_EMIT_CHAIN");
    char *k = inpath ? chain_key (inpath) : NULL;
    size_t n = (e ? strlen (e) : 0) + (k ? strlen (k) : 0) + 2;
    emit_chain = malloc (n);
    if (!emit_chain)
        return;
    snprintf (emit_chain, n, "%s%s", e ? e : "", k ? k : "");
    free (k);
}

/* Roda este mesmo programa (em modo header) sobre `path`, gravando em
 * out_dir/<nome do include>. Cada header e emitido uma vez por execucao. */
static void
emit_header (const char *path, const char *name, size_t len)
{
    if (!out_dir)
        return;
    for (int i = 0; i < nemitted; i++)
        if (!strcmp (emitted[i], path))
            return;
    if (nemitted < 1024)
        emitted[nemitted++] = strdup (path);

    char *key = chain_key (path);
    if (key && emit_chain && strstr (emit_chain, key)) /* ciclo de includes */
    {
        free (key);
        return;
    }
    free (key);

    char *outp = join_path (out_dir, name, len);
    char *od = dir_of (outp);
    if (*od)
        mkdir_p (od);

    fflush (NULL);
    pid_t pid = fork ();
    if (pid < 0)
    {
        perror ("fork");
        exit (1);
    }
    if (pid == 0)
    {
        char *k2 = chain_key (path);
        size_t n = (emit_chain ? strlen (emit_chain) : 0) + (k2 ? strlen (k2) : 0) + 2;
        char *nc = malloc (n);
        if (nc)
        {
            snprintf (nc, n, "%s%s", emit_chain ? emit_chain : "", k2 ? k2 : "");
            setenv ("CSTRUCTS_EMIT_CHAIN", nc, 1);
        }
        const char **av = malloc ((ninc * 2 + 12) * sizeof *av);
        int ac = 0;
        if (!av)
            _exit (127);
        av[ac++] = self_exe;
        av[ac++] = "-H";
        for (size_t d = 0; d < ninc; d++)
        {
            av[ac++] = "-I";
            av[ac++] = inc_dirs[d];
        }
        av[ac++] = "-o";
        av[ac++] = *od ? od : ".";
        av[ac++] = path;
        av[ac++] = outp;
        av[ac] = NULL;
        execvp (self_exe, (char *const *)av);
        perror (self_exe);
        _exit (127);
    }
    int st = 0;
    waitpid (pid, &st, 0);
    if (!WIFEXITED (st) || WEXITSTATUS (st) != 0)
        exit (1);
    free (od);
    free (outp);
}

/* -o dir sem saida explicita: dir/<nome-base da entrada> */
static char *
default_outpath (const char *inpath)
{
    const char *b = strrchr (inpath, '/');
    b = b ? b + 1 : inpath;
    return join_path (out_dir, b, strlen (b));
}

static int pre_depth; /* >0 enquanto le headers so para coletar tipos */

static void
prescan_file (const char *path)
{
    FILE *f = fopen (path, "rb");
    if (!f)
        return;
    char *src = read_all (f);
    fclose (f);

    char *saved_dir = cur_dir;
    int sdepth = depth, shdr = header_mode;
    long spend = pend;
    cur_dir = dir_of (path);
    depth = 0;
    pend = -1;
    header_mode = 1;
    pre_depth++;

    char *p1 = pass1 (src);
    sb_t discard;
    sb_init (&discard);
    proc_range (p1, 0, strlen (p1), &discard, 0);

    pre_depth--;
    free (discard.p);
    free (p1);
    free (src);
    free (cur_dir);
    cur_dir = saved_dir;
    depth = sdepth;
    pend = spend;
    header_mode = shdr;
}

/* line: "#   include "arq.h"" */
static void
include_hook (const char *line, size_t n)
{
    size_t i = 1, q;
    while (i < n && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (n - i < 7 || memcmp (line + i, "include", 7))
        return;
    i += 7;
    while (i < n && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (i >= n || line[i] != '"')
        return;
    q = ++i;
    while (q < n && line[q] != '"')
        q++;
    if (q >= n)
        return;

    char *path = join_path (cur_dir, line + i, q - i);
    FILE *f = fopen (path, "rb");
    for (size_t d = 0; !f && d < ninc; d++)
    {
        free (path);
        path = join_path (inc_dirs[d], line + i, q - i);
        f = fopen (path, "rb");
    }
    if (f)
    {
        fclose (f);
        if (!pre_depth)
            emit_header (path, line + i, q - i);
        if (!was_visited (path))
        {
            mark_visited (path);
            prescan_file (path);
        }
    }
    free (path);
}

static void
proc_range (const char *s, size_t i, size_t end, sb_t *out, int paren)
{
    int decl_ok = 1, raw = 0;

    while (i < end)
    {
        size_t r = skip_lex (s, i);
        if (r != i)
        {
            sb_putn (out, s + i, r - i);
            if (s[i] == '#')
            {
                include_hook (s + i, r - i);
                decl_ok = 1;
            }
            else if (s[i] != '/')
                decl_ok = 0;
            i = r;
            continue;
        }
        char c = s[i];
        if (isspace ((unsigned char)c))
        {
            sb_putc (out, c);
            i++;
            continue;
        }
        if (c == '{')
        {
            scope_push ();
            depth++;
            decl_ok = 1;
        }
        else if (c == '}')
        {
            scope_pop ();
            depth--;
            decl_ok = 1;
        }
        else if (c == ';')
        {
            decl_ok = 1;
        }
        else if (c == ',')
        {
            decl_ok = paren;
        }
        else if (c == '(')
        {
            parse_unary (s, &i, end, out);
            decl_ok = 0;
            raw = 0;
            continue;
        }
        else if (is_idstart (c))
        {
            size_t k = i;
            while (is_id (s[k]))
                k++;
            size_t n = k - i;
            if (raw)
            {
                raw = 0;
                sb_putn (out, s + i, n);
                i = k;
                continue;
            }
            if (word_is (s + i, n, "if") || word_is (s + i, n, "for")
                || word_is (s + i, n, "while") || word_is (s + i, n, "switch"))
            {
                size_t j = skipw (s, k, end);
                sb_putn (out, s + i, j - i);
                if (j < end && s[j] == '(')
                    proc_paren (s, &j, out);
                i = j;
                decl_ok = 0;
                continue;
            }
            if (word_is (s + i, n, "else") || word_is (s + i, n, "do"))
            {
                sb_putn (out, s + i, n);
                i = k;
                decl_ok = 1;
                continue;
            }
            if (in_list (s + i, n, k_stmt))
            {
                sb_putn (out, s + i, n);
                i = k;
                decl_ok = 0;
                continue;
            }
            size_t after;
            if (decl_ok && try_decl (s, i, end, paren, &after))
            {
                sb_putn (out, s + i, after - i);
                i = after;
                decl_ok = 0;
                continue;
            }
            parse_unary (s, &i, end, out);
            decl_ok = 0;
            continue;
        }
        else if (isdigit ((unsigned char)c))
        {
            size_t k = i;
            while (is_id (s[k]) || s[k] == '.')
                k++;
            sb_putn (out, s + i, k - i);
            i = k;
            decl_ok = 0;
            continue;
        }
        else
        {
            decl_ok = 0;
            if ((c == '.' && !isdigit ((unsigned char)s[i + 1]))
                || (c == '-' && s[i + 1] == '>'))
            {
                raw = 1;
                if (c == '-')
                {
                    sb_putc (out, c);
                    i++;
                    c = s[i];
                }
            }
        }
        sb_putc (out, c);
        i++;
    }
}

static char *
pass2 (const char *s)
{
    sb_t out;

    for (size_t i = 0; k_std[i]; i++)
        add_ent (&types, &ntypes, &ctypes, k_std[i], strlen (k_std[i]),
                 TY_UNK);
    sb_init (&out);
    proc_range (s, 0, strlen (s), &out, 0);
    return out.p;
}

/* ---------- main ---------- */

static char *
read_all (FILE *f)
{
    size_t len = 0, cap = 4096, n;
    char *buf = xrealloc (NULL, cap);

    while ((n = fread (buf + len, 1, cap - len - 1, f)) > 0)
    {
        len += n;
        if (len + 1 >= cap)
        {
            cap *= 2;
            buf = xrealloc (buf, cap);
        }
    }
    buf[len] = 0;
    return buf;
}

int
main (int argc, char **argv)
{
    FILE *in = stdin, *outf = stdout;
    const char *inpath = NULL, *outpath = NULL;
    char *def_out = NULL;

    self_exe = argv[0];
    for (int a = 1; a < argc; a++)
    {
        if (!strcmp (argv[a], "-H"))
        {
            header_mode = 1;
        }
        else if (!strcmp (argv[a], "-o") && a + 1 < argc)
        {
            out_dir = argv[++a];
        }
        else if (!strncmp (argv[a], "-I", 2))
        {
            char *d
                = argv[a][2] ? argv[a] + 2 : (a + 1 < argc ? argv[++a] : "");
            char *dd = dupn (d, strlen (d));
            PUSH (inc_dirs, ninc, cinc, dd);
        }
        else if (!inpath)
        {
            inpath = argv[a];
        }
        else if (!outpath)
        {
            outpath = argv[a];
        }
    }
    if (out_dir && inpath && strcmp (inpath, "-"))
    {
        mkdir_p (out_dir);
        chain_init (inpath);
        if (!outpath)
            outpath = def_out = default_outpath (inpath);
    }
    if (inpath && strcmp (inpath, "-"))
    {
        size_t l = strlen (inpath);
        if (!(in = fopen (inpath, "rb")))
            die ("nao consegui abrir '%s'", inpath);
        if ((l > 2 && !strcmp (inpath + l - 2, ".h"))
            || (l > 4 && !strcmp (inpath + l - 4, ".hpp")))
            header_mode = 1;
        cur_dir = dir_of (inpath);
        mark_visited (inpath);
    }
    if (outpath && !(outf = fopen (outpath, "wb")))
        die ("nao consegui criar '%s'", outpath);

    char *src = read_all (in);
    char *p1 = pass1 (src);
    char *p2 = pass2 (p1);

    fputs (p2, outf);
    if (outf != stdout)
        fclose (outf);
    return 0;
}
