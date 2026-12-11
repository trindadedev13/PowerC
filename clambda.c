/*
 * clambda: pre-processador de C com lambdas e captura de variaveis.
 *
 * Declaracao de tipos:
 *   #lambda  <ret> <Nome>(<params>);   ponteiro de funcao simples (sem
 * captura)
 *                                      -> typedef <ret> (*Nome)(<params>);
 *   #closure <ret> <Nome>(<params>);   closure = { fn, env } (aceita captura)
 *                                      -> typedef struct { <ret> (*fn)(void *,
 * ...); void *env; } Nome;
 *
 * Expressao lambda:
 *   @lambda(<params>){ ... }
 *   @lambda[<capturas>](<params>){ ... }
 *   @lambda[<capturas>] <ret> (<params>){ ... }      (ret explicito, opcional)
 *
 * Capturas (separadas por virgula), como em C++:
 *   nome          por valor (a closure guarda a sua propria copia)
 *   &nome         por referencia (a closure guarda um ponteiro)
 *   tipo nome     tipo explicito, quando a inferencia falha  (&tipo nome
 * tambem)
 *
 * Chamadas a variaveis de tipo #closure sao reescritas automaticamente:
 *   f(a, b)  ->  f.fn(f.env, a, b)
 *
 * Varios arquivos (.h e .c):
 *   `#include "x.h"` (aspas) e seguido: os tipos #lambda/#closure, os
 *   prototipos e as variaveis declaradas em x.h valem em quem o inclui. Basta
 *   rodar o clambda em cada .h e em cada .c. As pastas de busca sao a do
 *   arquivo e as dadas com -I. Em .h (ou com -H) os nomes gerados ganham um
 *   sufixo unico, para nao colidir com as lambdas do .c que o inclui.
 *
 * Compilar: cc -O2 -o clambda clambda.c
 * Usar:     ./clambda [-Idir]... [-H] [-o dir] in.c [out.c]
 *
 * Com -o dir, os headers (#include "x.h") seguidos tambem sao processados e
 * gravados em dir/x.h, ja transformados; o proprio in.c vai para
 * dir/<nome de in.c> se out.c nao for dado. Assim so e preciso rodar nos .c.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAXT 128
#define MAXF 1024
#define MAXP 16
#define MAXV 1024
#define MAXC 32
#define MAXE 32
#define MAXI 32
#define MAXVIS 256

typedef struct
{
    char *name, *ret;
    int closure;
} Type;

typedef struct
{
    char *name;
    char *ptypes[MAXP];
    int np;
} Func;

typedef struct
{
    char *name;
    Type *type;
} Var;

typedef struct
{
    char *d;
    size_t n, cap;
} Buf;

typedef struct
{
    size_t start, cap_s, cap_e, ret_s, ret_e, par_s, par_e, body_s, body_e;
    int has_caps, has_ret;
} Lam;

typedef struct
{
    int byref;
    char *name;
    char *type;
} Cap;

static Type types[MAXT];
static int ntypes;
static Func funcs[MAXF];
static int nfuncs;
static Var vars[MAXV];
static int nvars;

/* multi-arquivo */
static char *inc_dirs[MAXI];
static int ninc;
static char *visited[MAXVIS];
static int nvis;
static const char *cur_dir = "";
static int header_mode;
static char file_tag[64]; /* sufixo dos nomes gerados (so em .h) */

/* ---------- utilitarios ---------- */

static void
die (const char *m)
{
    fprintf (stderr, "erro: %s\n", m);
    exit (1);
}

static int
isid (char c)
{
    return isalnum ((unsigned char)c) || c == '_';
}
static int
isws (char c)
{
    return isspace ((unsigned char)c);
}

static char *
dupn (const char *s, size_t n)
{
    char *r = malloc (n + 1);
    if (!r)
        die ("sem memoria");
    memcpy (r, s, n);
    r[n] = 0;
    return r;
}

static char *
trimdup (const char *s, size_t n)
{
    while (n && isws (*s))
    {
        s++;
        n--;
    }
    while (n && isws (s[n - 1]))
        n--;
    return dupn (s, n);
}

static char *
xvasprintf (const char *fmt, va_list ap)
{
    va_list ap2;
    va_copy (ap2, ap);
    int n = vsnprintf (NULL, 0, fmt, ap);
    char *r = malloc ((size_t)n + 1);
    if (!r)
        die ("sem memoria");
    vsnprintf (r, (size_t)n + 1, fmt, ap2);
    va_end (ap2);
    return r;
}

static char *
xasprintf (const char *fmt, ...)
{
    va_list ap;
    va_start (ap, fmt);
    char *r = xvasprintf (fmt, ap);
    va_end (ap);
    return r;
}

static void
buf_addn (Buf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap)
    {
        b->cap = (b->n + n + 1) * 2;
        b->d = realloc (b->d, b->cap);
        if (!b->d)
            die ("sem memoria");
    }
    memcpy (b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = 0;
}

static void
buf_add (Buf *b, const char *s)
{
    buf_addn (b, s, strlen (s));
}

static void
buf_addf (Buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start (ap, fmt);
    char *t = xvasprintf (fmt, ap);
    va_end (ap);
    buf_add (b, t);
    free (t);
}

static char *
buf_take (Buf *b)
{
    return b->d ? b->d : strdup ("");
}

/* ---------- lexico basico ---------- */

/* Se s[i] comeca string/char/comentario, devolve indice logo apos; senao i. */
static size_t
skip (const char *s, size_t i)
{
    char c = s[i];
    if (c == '"' || c == '\'')
    {
        size_t j = i + 1;
        while (s[j] && s[j] != c)
        {
            if (s[j] == '\\' && s[j + 1])
                j++;
            j++;
        }
        return s[j] ? j + 1 : j;
    }
    if (c == '/' && s[i + 1] == '/')
    {
        while (s[i] && s[i] != '\n')
            i++;
        return i;
    }
    if (c == '/' && s[i + 1] == '*')
    {
        i += 2;
        while (s[i] && !(s[i] == '*' && s[i + 1] == '/'))
            i++;
        return s[i] ? i + 2 : i;
    }
    return i;
}

/* s[i] e '(' ou '{': devolve o indice do fecho correspondente. */
static size_t
match_close (const char *s, size_t i)
{
    char o = s[i], c = (o == '(') ? ')' : '}';
    int depth = 0;
    while (s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            i = j;
            continue;
        }
        if (s[i] == o)
            depth++;
        else if (s[i] == c && --depth == 0)
            return i;
        i++;
    }
    die ("delimitador sem fecho");
    return 0;
}

static int
line_start_p (const char *s, size_t i)
{
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t'))
        i--;
    return i == 0 || s[i - 1] == '\n';
}

/* Inicio da declaracao de topo que contem idx. */
static size_t
top_level_start (const char *s, size_t idx)
{
    int depth = 0;
    size_t pos = 0, i = 0, line_start = 0;
    while (i < idx && s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            i = j;
            continue;
        }
        char c = s[i];
        if (c == '{')
            depth++;
        else if (c == '}')
        {
            if (--depth == 0)
                pos = i + 1;
        }
        else if (c == ';' && depth == 0)
            pos = i + 1;
        else if (c == '\n')
        {
            size_t p = line_start;
            while (p < i && isws (s[p]))
                p++;
            if (depth == 0 && s[p] == '#')
                pos = i + 1;
            line_start = i + 1;
        }
        i++;
    }
    return pos;
}

static int
is_stmt_kw (const char *w, size_t n)
{
    static const char *kw[]
        = { "return", "else",     "goto",   "case",    "default",
            "break",  "continue", "do",     "typedef", "if",
            "while",  "for",      "switch", "sizeof",  NULL };
    for (int i = 0; kw[i]; i++)
        if (strlen (kw[i]) == n && !strncmp (kw[i], w, n))
            return 1;
    return 0;
}

/* ---------- tabelas ---------- */

static Type *
find_type (const char *name, size_t len)
{
    for (int i = 0; i < ntypes; i++)
        if (strlen (types[i].name) == len
            && !strncmp (types[i].name, name, len))
            return &types[i];
    return NULL;
}

static Func *
find_func (const char *name, size_t len)
{
    for (int i = 0; i < nfuncs; i++)
        if (strlen (funcs[i].name) == len
            && !strncmp (funcs[i].name, name, len))
            return &funcs[i];
    return NULL;
}

static Var *
find_var (const char *name, size_t len)
{
    for (int i = 0; i < nvars; i++)
        if (strlen (vars[i].name) == len && !strncmp (vars[i].name, name, len))
            return &vars[i];
    return NULL;
}

/* "useLambda l" -> "useLambda"; "int *p" -> "int *" */
static char *
param_type (const char *p, size_t n)
{
    char *t = trimdup (p, n);
    size_t len = strlen (t), q = len;
    while (q > 0 && isid (t[q - 1]))
        q--;
    if (q == 0 || q == len)
        return t;
    char *r = trimdup (t, q);
    free (t);
    return r;
}

/* Regista prototipos/definicoes de funcoes de topo. */
static void
collect_funcs (const char *s)
{
    size_t i = 0;
    int depth = 0, bol = 1;
    while (s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            i = j;
            bol = 0;
            continue;
        }
        char c = s[i];
        if (c == '\n')
        {
            bol = 1;
            i++;
            continue;
        }
        if (isws (c))
        {
            i++;
            continue;
        }
        if (bol && c == '#')
        {
            while (s[i] && s[i] != '\n')
                i++;
            continue;
        }
        bol = 0;
        if (c == '{')
            depth++;
        else if (c == '}')
            depth--;
        else if (depth == 0 && (isalpha ((unsigned char)c) || c == '_'))
        {
            size_t st = i;
            while (isid (s[i]))
                i++;
            size_t k = i;
            while (isws (s[k]))
                k++;
            if (s[k] == '(' && !is_stmt_kw (s + st, i - st) && nfuncs < MAXF)
            {
                size_t e = match_close (s, k);
                size_t m = e + 1;
                while (isws (s[m]))
                    m++;
                if (s[m] == '{' || s[m] == ';')
                {
                    Func *f = &funcs[nfuncs++];
                    f->name = dupn (s + st, i - st);
                    f->np = 0;
                    size_t a = k + 1;
                    int pd = 0;
                    for (size_t x = k + 1; x <= e; x++)
                    {
                        if (s[x] == '(')
                            pd++;
                        else if (s[x] == ')' && x != e)
                            pd--;
                        if ((s[x] == ',' && pd == 0) || x == e)
                        {
                            char *t = trimdup (s + a, x - a);
                            if (*t && f->np < MAXP)
                                f->ptypes[f->np++] = param_type (s + a, x - a);
                            free (t);
                            a = x + 1;
                        }
                    }
                }
            }
            continue;
        }
        i++;
    }
}

/* Variaveis declaradas com um tipo #lambda/#closure ("Tipo nome" seguido de =
 * ; , ) [). */
static void
collect_vars (const char *s)
{
    size_t i = 0;
    int bol = 1;
    const char *pw = NULL;
    size_t pl = 0;
    while (s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            i = j;
            bol = 0;
            pw = NULL;
            continue;
        }
        char c = s[i];
        if (c == '\n')
        {
            bol = 1;
            i++;
            continue;
        }
        if (isws (c))
        {
            i++;
            continue;
        }
        if (bol && c == '#')
        {
            while (s[i] && s[i] != '\n')
                i++;
            pw = NULL;
            continue;
        }
        bol = 0;
        if (isid (c))
        {
            size_t st = i;
            while (isid (s[i]))
                i++;
            if (pw)
            {
                Type *t = find_type (pw, pl);
                size_t k = i;
                while (isws (s[k]))
                    k++;
                if (t && !is_stmt_kw (s + st, i - st) && s[k]
                    && strchr ("=;,)[", s[k]) && nvars < MAXV
                    && !find_var (s + st, i - st))
                {
                    vars[nvars].name = dupn (s + st, i - st);
                    vars[nvars].type = t;
                    nvars++;
                }
            }
            pw = s + st;
            pl = i - st;
            continue;
        }
        pw = NULL;
        i++;
    }
}

/* ---------- parsing de @lambda ---------- */

static void
parse_lambda (const char *s, size_t p, Lam *L)
{
    memset (L, 0, sizeof *L);
    L->start = p;
    size_t i = p + 7;
    while (isws (s[i]))
        i++;
    if (s[i] == '[')
    {
        size_t j = i + 1;
        int d = 1;
        while (s[j] && d)
        {
            if (s[j] == '[')
                d++;
            else if (s[j] == ']')
                d--;
            j++;
        }
        if (d)
            die ("@lambda: ']' em falta");
        L->has_caps = 1;
        L->cap_s = i + 1;
        L->cap_e = j - 1;
        i = j;
        while (isws (s[i]))
            i++;
    }
    if (s[i] != '(')
    {
        const char *po = strchr (s + i, '(');
        if (!po)
            die ("@lambda mal formado");
        L->has_ret = 1;
        L->ret_s = i;
        L->ret_e = (size_t)(po - s);
        i = L->ret_e;
    }
    L->par_s = i + 1;
    L->par_e = match_close (s, i);
    size_t b = L->par_e + 1;
    while (isws (s[b]))
        b++;
    if (s[b] != '{')
        die ("@lambda sem corpo");
    L->body_s = b;
    L->body_e = match_close (s, b);
}

static int
parse_caps (const char *s, const Lam *L, Cap *caps)
{
    int n = 0;
    if (!L->has_caps)
        return 0;
    size_t a = L->cap_s, e = L->cap_e;
    for (size_t x = a; x <= e; x++)
    {
        if (x < e && s[x] != ',')
            continue;
        char *t = trimdup (s + a, x - a);
        a = x + 1;
        if (!*t)
        {
            free (t);
            continue;
        }
        if (n >= MAXC)
            die ("demasiadas capturas");
        Cap *c = &caps[n++];
        char *r = t;
        c->byref = 0;
        if (*r == '&')
        {
            c->byref = 1;
            r++;
            while (isws (*r))
                r++;
        }
        size_t len = strlen (r), q = len;
        while (q > 0 && isid (r[q - 1]))
            q--;
        if (q == len)
            die ("captura invalida");
        c->name = strdup (r + q);
        c->type = q ? trimdup (r, q) : NULL;
        free (t);
    }
    return n;
}

/* ---------- inferencia de tipos de variaveis ---------- */

/* Copia de p[0..n) com comentarios trocados por espacos. */
static char *
clean_piece (const char *p, size_t n)
{
    char *t = dupn (p, n);
    size_t i = 0;
    while (t[i])
    {
        size_t j = skip (t, i);
        if (j != i)
        {
            if (t[i] == '/')
                memset (t + i, ' ', j - i);
            i = j;
        }
        else
            i++;
    }
    return t;
}

static char *
strip_storage (const char *t)
{
    static const char *sc[]
        = { "static", "register", "auto", "extern", "_Thread_local", NULL };
    Buf b = { 0 };
    size_t i = 0;
    while (t[i])
    {
        if (isid (t[i]))
        {
            size_t st = i;
            while (isid (t[i]))
                i++;
            int drop = 0;
            for (int k = 0; sc[k]; k++)
                if (strlen (sc[k]) == i - st
                    && !strncmp (sc[k], t + st, i - st))
                    drop = 1;
            if (drop)
            {
                while (isws (t[i]))
                    i++;
            }
            else
                buf_addn (&b, t + st, i - st);
        }
        else
        {
            buf_addn (&b, t + i, 1);
            i++;
        }
    }
    char *r = trimdup (buf_take (&b), b.n);
    free (b.d);
    return r;
}

/* O trecho p[0..n) e uma declaracao que declara `name`? Devolve o tipo
 * (malloc) ou NULL. */
static char *
decl_in_piece (const char *pp, size_t n, const char *name)
{
    char *p = clean_piece (pp, n);
    char *base = NULL, *res = NULL;
    size_t a = 0;
    int depth = 0, first = 1, ok = 1;
    for (size_t x = 0; x <= n && ok; x++)
    {
        if (x < n)
        {
            char c = p[x];
            if (c == '(' || c == '[' || c == '{')
                depth++;
            else if (c == ')' || c == ']' || c == '}')
                depth--;
            if (!(c == ',' && depth == 0))
                continue;
        }
        size_t e = a;
        while (e < x && p[e] != '=')
            e++;
        if (e + 1 < x && p[e + 1] == '=')
        {
            ok = 0;
            break;
        }
        size_t hs = a, he = e;
        while (hs < he && isws (p[hs]))
            hs++;
        while (he > hs && isws (p[he - 1]))
            he--;
        if (he == hs)
        {
            ok = 0;
            break;
        }
        for (size_t q = hs; q < he; q++)
            if (!isid (p[q]) && !isws (p[q]) && p[q] != '*')
            {
                ok = 0;
                break;
            }
        if (!ok)
            break;
        size_t ne = he, ns = he;
        while (ns > hs && isid (p[ns - 1]))
            ns--;
        if (ns == ne)
        {
            ok = 0;
            break;
        }
        size_t te = ns;
        while (te > hs && isws (p[te - 1]))
            te--;
        size_t ss = te;
        while (ss > hs && (p[ss - 1] == '*' || isws (p[ss - 1])))
            ss--;
        if (first)
        {
            if (ss == hs)
            {
                ok = 0;
                break;
            }
            size_t w = hs;
            while (w < ss && isid (p[w]))
                w++;
            if (!(isalpha ((unsigned char)p[hs]) || p[hs] == '_')
                || is_stmt_kw (p + hs, w - hs))
            {
                ok = 0;
                break;
            }
            base = trimdup (p + hs, ss - hs);
            first = 0;
        }
        else if (ss != hs)
        {
            ok = 0;
            break;
        }
        if (strlen (name) == ne - ns && !strncmp (p + ns, name, ne - ns))
        {
            int stars = 0;
            for (size_t q = ss; q < te; q++)
                if (p[q] == '*')
                    stars++;
            Buf b = { 0 };
            buf_add (&b, base);
            if (stars)
            {
                buf_add (&b, " ");
                for (int k = 0; k < stars; k++)
                    buf_add (&b, "*");
            }
            res = strip_storage (buf_take (&b));
            free (b.d);
            break;
        }
        a = x + 1;
    }
    free (base);
    free (p);
    return res;
}

/* Ultima declaracao de `name` nas instrucoes de s[from..to). */
static char *
find_decl_in_range (const char *s, size_t from, size_t to, const char *name)
{
    char *res = NULL;
    size_t ps = from, i = from;
    while (i < to && s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            i = j;
            continue;
        }
        if (s[i] == '@' && !strncmp (s + i, "@lambda", 7))
        {
            Lam L;
            parse_lambda (s, i, &L);
            i = L.body_e + 1;
            continue;
        }
        if (s[i] == '#' && line_start_p (s, i))
        {
            while (s[i] && s[i] != '\n')
                i++;
            ps = i;
            continue;
        }
        char c = s[i];
        if (c == ';' || c == '{' || c == '}')
        {
            char *t = decl_in_piece (s + ps, i - ps, name);
            if (t)
            {
                free (res);
                res = t;
            }
            ps = i + 1;
        }
        i++;
    }
    return res;
}

static char *
params_lookup (const char *p, size_t n, const char *name)
{
    size_t a = 0;
    int d = 0;
    for (size_t x = 0; x <= n; x++)
    {
        if (x < n)
        {
            if (p[x] == '(' || p[x] == '[')
                d++;
            else if (p[x] == ')' || p[x] == ']')
                d--;
            if (!(p[x] == ',' && d == 0))
                continue;
        }
        char *t = decl_in_piece (p + a, x - a, name);
        if (t)
            return t;
        a = x + 1;
    }
    return NULL;
}

/* Tipo da variavel `name` visivel no ponto idx (dentro de lambdas e da funcao
 * envolvente). */
static char *
infer_decl_type (const char *s, const char *name, size_t idx)
{
    Lam enc[MAXE];
    int ne = 0;
    for (const char *q = s;
         (q = strstr (q, "@lambda")) && (size_t)(q - s) < idx; q++)
    {
        Lam L;
        parse_lambda (s, (size_t)(q - s), &L);
        if (L.body_s < idx && idx < L.body_e && ne < MAXE)
            enc[ne++] = L;
    }
    size_t cur_end = idx;
    for (int k = ne - 1; k >= 0; k--)
    {
        Lam *L = &enc[k];
        char *t = find_decl_in_range (s, L->body_s + 1, cur_end, name);
        if (t)
            return t;
        t = params_lookup (s + L->par_s, L->par_e - L->par_s, name);
        if (t)
            return t;
        Cap caps[MAXC];
        int nc = parse_caps (s, L, caps);
        for (int c = 0; c < nc; c++)
            if (!strcmp (caps[c].name, name))
                return caps[c].type ? strdup (caps[c].type)
                                    : infer_decl_type (s, name, L->start);
        cur_end = L->start;
    }
    size_t at = top_level_start (s, cur_end);
    size_t b = at;
    while (s[b] && s[b] != '{')
        b++;
    if (b >= cur_end)
        return NULL;
    char *t = find_decl_in_range (s, b + 1, cur_end, name);
    if (t)
        return t;
    const char *po = memchr (s + at, '(', b - at);
    if (po)
    {
        size_t pe = match_close (s, (size_t)(po - s));
        return params_lookup (po + 1, pe - (size_t)(po - s) - 1, name);
    }
    return NULL;
}

/* Tipo #lambda/#closure esperado no ponto idx (argumento, inicializacao ou
 * atribuicao). */
static Type *
infer_target (const char *s, size_t idx)
{
    long j = (long)idx - 1;
    int depth = 0, commas = 0;
    while (j >= 0)
    {
        char ch = s[j];
        if (ch == ')' || ch == ']' || ch == '}')
            depth++;
        else if (ch == '(' || ch == '[' || ch == '{')
        {
            if (!depth)
                break;
            depth--;
        }
        else if (ch == ',' && !depth)
            commas++;
        j--;
    }
    if (j >= 0 && s[j] == '(')
    {
        long e = j;
        while (e > 0 && isws (s[e - 1]))
            e--;
        long st = e;
        while (st > 0 && isid (s[st - 1]))
            st--;
        if (st < e)
        {
            Func *f = find_func (s + st, (size_t)(e - st));
            if (f && commas < f->np)
            {
                Type *t = find_type (f->ptypes[commas],
                                     strlen (f->ptypes[commas]));
                if (t)
                    return t;
            }
        }
    }
    long k = (long)idx;
    while (k > 0 && isws (s[k - 1]))
        k--;
    if (k > 0 && s[k - 1] == '=' && (k < 2 || !strchr ("=!<>", s[k - 2])))
    {
        k--;
        while (k > 0 && isws (s[k - 1]))
            k--;
        long ve = k;
        while (k > 0 && isid (s[k - 1]))
            k--;
        long vs = k;
        while (k > 0 && isws (s[k - 1]))
            k--;
        if (k > 0 && isid (s[k - 1]))
        { /* Tipo x = ... */
            long te = k;
            while (k > 0 && isid (s[k - 1]))
                k--;
            Type *t = find_type (s + k, (size_t)(te - k));
            if (t)
                return t;
        }
        else if (ve > vs)
        { /* x = ... */
            Var *v = find_var (s + vs, (size_t)(ve - vs));
            if (v)
                return v->type;
        }
    }
    return NULL;
}

/* ---------- multi-arquivo: #include "x.h" ---------- */

static char *expand_decls (const char *src);
static void collect_vars (const char *s);
static void collect_funcs (const char *s);

static char *
read_file (const char *path)
{
    FILE *f = fopen (path, "rb");
    if (!f)
        return NULL;
    Buf b = { 0 };
    char tmp[4096];
    size_t n;
    while ((n = fread (tmp, 1, sizeof tmp, f)) > 0)
        buf_addn (&b, tmp, n);
    fclose (f);
    return buf_take (&b);
}

static char *
dir_of (const char *path)
{
    const char *sl = strrchr (path, '/');
    return sl ? dupn (path, (size_t)(sl - path)) : dupn ("", 0);
}

static char *
join_path (const char *dir, const char *name, size_t len)
{
    size_t dl = strlen (dir);
    char *r = malloc (dl + len + 2);
    if (!r)
        die ("sem memoria");
    if (dl)
    {
        memcpy (r, dir, dl);
        r[dl++] = '/';
    }
    memcpy (r + dl, name, len);
    r[dl + len] = 0;
    return r;
}

static int
seen_path (const char *p)
{
    for (int i = 0; i < nvis; i++)
        if (!strcmp (visited[i], p))
            return 1;
    return 0;
}

static void
mark_path (const char *p)
{
    if (nvis < MAXVIS)
        visited[nvis++] = strdup (p);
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
    const char *e = getenv ("CLAMBDA_EMIT_CHAIN");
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
            setenv ("CLAMBDA_EMIT_CHAIN", nc, 1);
        }
        const char *av[(MAXI * 1 + 12)];
        int ac = 0;
        av[ac++] = self_exe;
        av[ac++] = "-H";
        for (int d = 0; d < ninc; d++)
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

static void prescan_includes (const char *src, const char *dir, int top);

/* Le um header: registra os seus tipos, prototipos e variaveis. */
static void
load_header (const char *name, size_t len, const char *dir, int top)
{
    char *path = join_path (dir, name, len);
    char *txt = read_file (path);
    for (int d = 0; !txt && d < ninc; d++)
    {
        free (path);
        path = join_path (inc_dirs[d], name, len);
        txt = read_file (path);
    }
    if (txt && top)
        emit_header (path, name, len);
    if (txt && !seen_path (path))
    {
        mark_path (path);
        char *hd = dir_of (path);
        prescan_includes (txt, hd, 0); /* dependencias primeiro */
        char *e = expand_decls (txt);
        collect_vars (e);
        collect_funcs (e);
        free (e);
        free (hd);
    }
    free (txt);
    free (path);
}

static void
prescan_includes (const char *src, const char *dir, int top)
{
    const char *p = src;
    while (*p)
    {
        const char *le = strchr (p, '\n');
        if (!le)
            le = p + strlen (p);
        const char *q = p;
        while (q < le && (*q == ' ' || *q == '\t'))
            q++;
        if (q < le && *q == '#')
        {
            q++;
            while (q < le && (*q == ' ' || *q == '\t'))
                q++;
            if (le - q > 7 && !strncmp (q, "include", 7))
            {
                q += 7;
                while (q < le && (*q == ' ' || *q == '\t'))
                    q++;
                if (q < le && *q == '"')
                {
                    const char *e = memchr (q + 1, '"', (size_t)(le - q - 1));
                    if (e)
                        load_header (q + 1, (size_t)(e - (q + 1)), dir, top);
                }
            }
        }
        p = *le ? le + 1 : le;
    }
}

static void
set_file_tag (const char *path)
{
    const char *b = strrchr (path, '/');
    unsigned h = 2166136261u;
    size_t k = 0;
    b = b ? b + 1 : path;
    for (const char *c = path; *c; c++)
        h = (h ^ (unsigned char)*c) * 16777619u;
    for (; *b && k < 24; b++)
        file_tag[k++] = isid (*b) ? *b : '_';
    snprintf (file_tag + k, sizeof file_tag - k, "_%08x_", h);
}

/* ---------- transformacoes ---------- */

/* "#lambda ..." / "#closure ..." -> typedef, e regista o tipo. */
static char *
expand_decls (const char *src)
{
    Buf out = { 0 };
    const char *p = src;
    while (*p)
    {
        const char *le = strchr (p, '\n');
        if (!le)
            le = p + strlen (p);
        const char *q = p;
        while (q < le && (*q == ' ' || *q == '\t'))
            q++;
        int kind = 0;
        size_t dl = 0;
        if (!strncmp (q, "#lambda", 7) && isws (q[7]))
        {
            kind = 1;
            dl = 7;
        }
        else if (!strncmp (q, "#closure", 8) && isws (q[8]))
        {
            kind = 2;
            dl = 8;
        }
        if (kind)
        {
            const char *rest = q + dl;
            const char *po = memchr (rest, '(', (size_t)(le - rest));
            const char *pc = NULL;
            for (const char *x = le; x > rest; x--)
                if (x[-1] == ')')
                {
                    pc = x - 1;
                    break;
                }
            if (!po || !pc || pc < po)
                die ("#lambda/#closure mal formado");
            const char *ne = po;
            while (ne > rest && isws (ne[-1]))
                ne--;
            const char *ns = ne;
            while (ns > rest && isid (ns[-1]))
                ns--;
            if (ns == ne)
                die ("#lambda/#closure sem nome");
            char *name = dupn (ns, (size_t)(ne - ns));
            char *ret = trimdup (rest, (size_t)(ns - rest));
            char *params = trimdup (po + 1, (size_t)(pc - po - 1));
            if (ntypes >= MAXT)
                die ("demasiados tipos");
            types[ntypes].name = name;
            types[ntypes].ret = ret;
            types[ntypes].closure = (kind == 2);
            ntypes++;
            if (kind == 1)
            {
                buf_addf (&out, "typedef %s (*%s)(%s);", ret, name, params);
            }
            else
            {
                int nop = !*params || !strcmp (params, "void");
                buf_addf (
                    &out,
                    "typedef struct { %s (*fn)(void *%s%s); void *env; } %s;",
                    ret, nop ? "" : ", ", nop ? "" : params, name);
            }
            free (params);
        }
        else
        {
            buf_addn (&out, p, (size_t)(le - p));
        }
        if (*le == '\n')
        {
            buf_addn (&out, "\n", 1);
            p = le + 1;
        }
        else
            p = le;
    }
    return buf_take (&out);
}

/* f(a, b) -> f.fn(f.env, a, b) para variaveis de tipo #closure. */
static char *
rewrite_calls (const char *s)
{
    Buf b = { 0 };
    size_t i = 0;
    int bol = 1;
    while (s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            buf_addn (&b, s + i, j - i);
            i = j;
            bol = 0;
            continue;
        }
        char c = s[i];
        if (c == '\n')
        {
            buf_addn (&b, "\n", 1);
            i++;
            bol = 1;
            continue;
        }
        if (isws (c))
        {
            buf_addn (&b, s + i, 1);
            i++;
            continue;
        }
        if (bol && c == '#')
        {
            size_t st = i;
            while (s[i] && s[i] != '\n')
                i++;
            buf_addn (&b, s + st, i - st);
            continue;
        }
        bol = 0;
        if (isid (c))
        {
            size_t st = i;
            while (isid (s[i]))
                i++;
            size_t wl = i - st;
            Var *v = find_var (s + st, wl);
            if (v && v->type->closure)
            {
                size_t k = st;
                while (k > 0 && isws (s[k - 1]))
                    k--;
                int member = (k > 0 && s[k - 1] == '.')
                             || (k > 1 && s[k - 1] == '>' && s[k - 2] == '-')
                             || (k > 0 && s[k - 1] == '@');
                size_t m = i;
                while (isws (s[m]))
                    m++;
                if (!member && s[m] == '(')
                {
                    char *w = dupn (s + st, wl);
                    buf_addf (&b, "%s.fn(%s.env", w, w);
                    free (w);
                    size_t m2 = m + 1;
                    while (isws (s[m2]))
                        m2++;
                    if (s[m2] != ')')
                        buf_add (&b, ", ");
                    i = m + 1;
                    continue;
                }
            }
            buf_addn (&b, s + st, wl);
            continue;
        }
        buf_addn (&b, s + i, 1);
        i++;
    }
    return buf_take (&b);
}

/* Troca o identificador `name` por `repl` (ignora membros, strings e
 * comentarios). */
static char *
subst_ident (const char *s, const char *name, const char *repl)
{
    Buf b = { 0 };
    size_t n = strlen (name), i = 0;
    while (s[i])
    {
        size_t j = skip (s, i);
        if (j != i)
        {
            buf_addn (&b, s + i, j - i);
            i = j;
            continue;
        }
        if (isid (s[i]))
        {
            size_t st = i;
            while (isid (s[i]))
                i++;
            if (i - st == n && !strncmp (s + st, name, n))
            {
                size_t k = st;
                while (k > 0 && isws (s[k - 1]))
                    k--;
                int member = (k > 0 && s[k - 1] == '.')
                             || (k > 1 && s[k - 1] == '>' && s[k - 2] == '-');
                if (!member)
                {
                    buf_add (&b, repl);
                    continue;
                }
            }
            buf_addn (&b, s + st, i - st);
            continue;
        }
        buf_addn (&b, s + i, 1);
        i++;
    }
    return buf_take (&b);
}

static void
check_param_conflicts (const char *params, Cap *caps, int nc)
{
    size_t n = strlen (params), a = 0;
    int d = 0;
    for (size_t x = 0; x <= n; x++)
    {
        if (x < n)
        {
            if (params[x] == '(')
                d++;
            else if (params[x] == ')')
                d--;
            if (!(params[x] == ',' && d == 0))
                continue;
        }
        char *t = trimdup (params + a, x - a);
        size_t len = strlen (t), q = len;
        while (q > 0 && isid (t[q - 1]))
            q--;
        for (int k = 0; k < nc; k++)
            if (!strcmp (t + q, caps[k].name))
            {
                fprintf (
                    stderr,
                    "erro: parametro '%s' tem o mesmo nome de uma captura\n",
                    caps[k].name);
                exit (1);
            }
        free (t);
        a = x + 1;
    }
}

static char *
process (const char *src)
{
    prescan_includes (src, cur_dir, 1);
    char *s = expand_decls (src);
    collect_vars (s);
    {
        char *t = rewrite_calls (s);
        free (s);
        s = t;
    }
    collect_funcs (s);
    int counter = 0;
    for (;;)
    {
        /* a ultima ocorrencia nao contem outras lambdas dentro */
        char *last = NULL, *q = s;
        while ((q = strstr (q, "@lambda")))
        {
            last = q;
            q++;
        }
        if (!last)
            break;
        size_t idx = (size_t)(last - s);

        Lam L;
        parse_lambda (s, idx, &L);
        char *params = trimdup (s + L.par_s, L.par_e - L.par_s);
        char *body = dupn (s + L.body_s, L.body_e - L.body_s + 1);
        Cap caps[MAXC];
        int nc = parse_caps (s, &L, caps);
        Type *target = infer_target (s, idx);
        int closure = target && target->closure;
        if (nc && !closure)
            die ("capturas exigem um tipo declarado com #closure (nao deu "
                 "para inferir o tipo alvo da lambda)");

        char *ret
            = L.has_ret ? trimdup (s + L.ret_s, L.ret_e - L.ret_s) : NULL;
        if (!ret)
        {
            if (target)
                ret = strdup (target->ret);
            else
            {
                fprintf (stderr,
                         "aviso: tipo de retorno nao inferido, a usar int\n");
                ret = strdup ("int");
            }
        }
        for (int k = 0; k < nc; k++)
        {
            if (!caps[k].type)
                caps[k].type = infer_decl_type (s, caps[k].name, idx);
            if (!caps[k].type)
            {
                fprintf (stderr,
                         "erro: nao consegui inferir o tipo de '%s'; use "
                         "@lambda[tipo %s]\n",
                         caps[k].name, caps[k].name);
                exit (1);
            }
        }
        check_param_conflicts (params, caps, nc);

        int id = ++counter;
        char *name = xasprintf ("_generated_lambda_%s%d", file_tag, id);
        char *envname = xasprintf ("_lambda_env_%s%d", file_tag, id);

        /* substitui as variaveis capturadas dentro do corpo */
        char *nb = body;
        for (int k = 0; k < nc; k++)
        {
            char *repl = xasprintf (caps[k].byref ? "(*_env->%s)" : "_env->%s",
                                    caps[k].name);
            char *t = subst_ident (nb, caps[k].name, repl);
            free (repl);
            free (nb);
            nb = t;
        }

        Buf fn = { 0 };
        if (nc)
        {
            buf_addf (&fn, "struct %s {\n", envname);
            for (int k = 0; k < nc; k++)
                buf_addf (&fn, "    %s %s%s;\n", caps[k].type,
                          caps[k].byref ? "*" : "", caps[k].name);
            buf_add (&fn, "};\n\n");
        }
        int noparams = !*params || !strcmp (params, "void");
        if (closure)
            buf_addf (&fn, "static %s\n%s(void *_env_%s%s)\n", ret, name,
                      noparams ? "" : ", ", noparams ? "" : params);
        else
            buf_addf (&fn, "static %s\n%s(%s)\n", ret, name,
                      noparams ? "void" : params);

        buf_addn (&fn, "{", 1);
        if (closure && nc)
            buf_addf (&fn,
                      "\n    struct %s *const _env = (struct %s *)_env_;"
                      "\n    (void)_env;",
                      envname, envname);
        else if (closure)
            buf_add (&fn, "\n    (void)_env_;");
        buf_add (&fn, nb + 1);
        buf_add (&fn, "\n\n");

        /* expressao que substitui a lambda */
        char *expr;
        if (!closure)
        {
            expr = strdup (name);
        }
        else if (!nc)
        {
            expr = xasprintf ("(%s){ %s, (void *)0 }", target->name, name);
        }
        else
        {
            Buf init = { 0 };
            for (int k = 0; k < nc; k++)
                buf_addf (&init, "%s%s%s", k ? ", " : "",
                          caps[k].byref ? "&" : "", caps[k].name);
            expr = xasprintf ("(%s){ %s, &(struct %s){ %s } }",
                              target->name, name, envname, init.d);
            free (init.d);
        }

        char *fnstr = buf_take (&fn);
        char *t = xasprintf ("%.*s%s%s", (int)idx, s, expr, s + L.body_e + 1);
        size_t at = top_level_start (t, idx);
        const char *rest = t + at;
        while (*rest == '\n')
            rest++;
        char *ns = xasprintf ("%.*s%s%s%s", (int)at, t, at ? "\n\n" : "",
                              fnstr, rest);

        free (s);
        free (t);
        free (fnstr);
        free (name);
        free (envname);
        free (nb);
        free (params);
        free (ret);
        free (expr);
        s = ns;
    }
    return s;
}

int
main (int argc, char **argv)
{
    const char *inpath = NULL, *outpath = NULL;
    self_exe = argv[0];
    for (int a = 1; a < argc; a++)
    {
        if (!strcmp (argv[a], "-H"))
            header_mode = 1;
        else if (!strcmp (argv[a], "-o") && a + 1 < argc)
            out_dir = argv[++a];
        else if (!strncmp (argv[a], "-I", 2))
        {
            const char *d = argv[a][2] ? argv[a] + 2
                                       : (a + 1 < argc ? argv[++a] : "");
            if (ninc < MAXI)
                inc_dirs[ninc++] = strdup (d);
        }
        else if (!inpath)
            inpath = argv[a];
        else if (!outpath)
            outpath = argv[a];
    }
    if (!inpath)
    {
        fprintf (stderr, "uso: %s [-Idir]... [-H] [-o dir] in.c [out.c]\n",
                 argv[0]);
        return 1;
    }
    char *def_out = NULL;
    if (out_dir)
    {
        mkdir_p (out_dir);
        chain_init (inpath);
        if (!outpath)
            outpath = def_out = default_outpath (inpath);
    }
    char *src = read_file (inpath);
    if (!src)
    {
        perror (inpath);
        return 1;
    }
    size_t l = strlen (inpath);
    if ((l > 2 && !strcmp (inpath + l - 2, ".h"))
        || (l > 4 && !strcmp (inpath + l - 4, ".hpp")))
        header_mode = 1;
    if (header_mode)
        set_file_tag (inpath);
    cur_dir = dir_of (inpath);
    mark_path (inpath);

    char *out = process (src);
    FILE *o = outpath ? fopen (outpath, "wb") : stdout;
    if (!o)
    {
        perror (outpath);
        return 1;
    }
    fputs (out, o);
    if (outpath)
        fclose (o);
    return 0;
}
