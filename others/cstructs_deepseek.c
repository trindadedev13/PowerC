#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

typedef struct { int type; char *text; } Tok;
static Tok *toks; static int ntoks, captoks;

static void push_tok(int t, const char *s, int len) {
    if (ntoks >= captoks) {
        captoks = captoks ? captoks * 2 : 256;
        toks = realloc(toks, captoks * sizeof(Tok));
        if (!toks) { perror("realloc"); exit(1); }
    }
    toks[ntoks].type = t;
    toks[ntoks].text = strndup(s, len);
    ntoks++;
}

static void tokenize(const char *src) {
    const char *p = src;
    while (*p) {
        if (isspace((unsigned char)*p)) { p++; continue; }
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (p[0] == '/' && p[1] == '*') { p += 2; while (*p && !(p[0]=='*'&&p[1]=='/')) p++; if (*p) p += 2; continue; }
        if (isalpha((unsigned char)*p) || *p == '_') {
            const char *s = p;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            push_tok(1, s, p - s); continue;
        }
        if (isdigit((unsigned char)*p)) {
            const char *s = p;
            while (isalnum((unsigned char)*p) || *p == '.') p++;
            push_tok(2, s, p - s); continue;
        }
        if (*p == '"' || *p == '\'') {
            char q = *p; const char *s = p++;
            while (*p && *p != q) { if (*p == '\\') p++; if (*p) p++; }
            if (*p) p++;
            push_tok(3, s, p - s); continue;
        }
        if (p[0] == '-' && p[1] == '>') { push_tok(4, p, 2); p += 2; continue; }
        push_tok(4, p, 1); p++;
    }
    push_tok(0, "", 0);
}

static int is_ident(int i)          { return i >= 0 && i < ntoks && toks[i].type == 1; }
static int is_punct_str(int i, const char *s) { return i >= 0 && i < ntoks && toks[i].type == 4 && strcmp(toks[i].text, s) == 0; }
static int is_ident_str(int i, const char *s) { return i >= 0 && i < ntoks && toks[i].type == 1 && strcmp(toks[i].text, s) == 0; }

/* --- tabela de structs e métodos --- */
typedef struct { char *name; char **methods; int n_methods, cap; } StructInfo;
static StructInfo *structs; static int n_structs, cap_structs;

static StructInfo *find_struct(const char *name) {
    for (int i = 0; i < n_structs; i++) if (strcmp(structs[i].name, name) == 0) return &structs[i];
    return NULL;
}
static StructInfo *find_or_add_struct(const char *name) {
    StructInfo *s = find_struct(name); if (s) return s;
    if (n_structs >= cap_structs) {
        cap_structs = cap_structs ? cap_structs * 2 : 16;
        structs = realloc(structs, cap_structs * sizeof(StructInfo));
    }
    s = &structs[n_structs++];
    s->name = strdup(name); s->methods = NULL; s->n_methods = s->cap = 0;
    return s;
}
static void add_method(StructInfo *s, const char *m) {
    if (s->n_methods >= s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->methods = realloc(s->methods, s->cap * sizeof(char*));
    }
    s->methods[s->n_methods++] = strdup(m);
}
static int has_method(StructInfo *s, const char *m) {
    for (int i = 0; i < s->n_methods; i++) if (strcmp(s->methods[i], m) == 0) return 1;
    return 0;
}

/* --- tabela de variáveis --- */
typedef struct { char *name; char *type; int is_ptr; } Var;
static Var *vars; static int n_vars, cap_vars;

static void add_var(const char *name, const char *type, int is_ptr) {
    for (int i = 0; i < n_vars; i++) if (strcmp(vars[i].name, name) == 0) {
        free(vars[i].type); vars[i].type = strdup(type); vars[i].is_ptr = is_ptr; return;
    }
    if (n_vars >= cap_vars) {
        cap_vars = cap_vars ? cap_vars * 2 : 32;
        vars = realloc(vars, cap_vars * sizeof(Var));
    }
    vars[n_vars].name = strdup(name); vars[n_vars].type = strdup(type); vars[n_vars].is_ptr = is_ptr;
    n_vars++;
}
static Var *find_var(const char *name) {
    for (int i = 0; i < n_vars; i++) if (strcmp(vars[i].name, name) == 0) return &vars[i];
    return NULL;
}

static void emit(const char *s) { fputs(s, stdout); }
static void emit_nl(void) { putchar('\n'); }

static int match_brace(int start) {
    int d = 0;
    for (int i = start; i < ntoks; i++) {
        if (is_punct_str(i, "{")) d++;
        else if (is_punct_str(i, "}")) { d--; if (d == 0) return i; }
    }
    return -1;
}

typedef struct { int ret_start, method_name_idx, open_paren, close_paren, body_start, body_end; } MethodRange;

static void process_tokens(int start, int end);

static int process_struct(int i) {
    const char *name = toks[i+1].text;
    int open = i + 2;
    int close = match_brace(open);
    if (close < 0) { emit(toks[i].text); emit(" "); emit(toks[i+1].text); emit(" "); return i + 2; }

    StructInfo *si = find_or_add_struct(name);
    emit("struct "); emit(name); emit(" {\n");

    MethodRange *methods = NULL; int n_m = 0, cap_m = 0;

    int j = open + 1;
    while (j < close) {
        int k = j, depth_p = 0, depth_b = 0, is_method = 0, sep = -1;
        while (k < close) {
            if (is_punct_str(k, "(")) depth_p++;
            else if (is_punct_str(k, ")")) depth_p--;
            else if (is_punct_str(k, "{")) { if (depth_p == 0) { is_method = 1; sep = k; break; } else depth_b++; }
            else if (is_punct_str(k, "}")) depth_b--;
            else if (is_punct_str(k, ";") && depth_p == 0 && depth_b == 0) { sep = k; break; }
            k++;
        }
        if (sep < 0) break;

        if (!is_method) {                        /* campo */
            for (int m = j; m <= sep; m++) { emit(toks[m].text); emit(" "); }
            emit_nl();
            j = sep + 1;
        } else {                                 /* método */
            int close_paren = sep - 1, open_paren = -1, d = 0;
            for (int m = close_paren; m >= j; m--) {
                if (is_punct_str(m, ")")) d++;
                else if (is_punct_str(m, "(")) { d--; if (d == 0) { open_paren = m; break; } }
            }
            int method_name_idx = open_paren - 1;
            add_method(si, toks[method_name_idx].text);
            int body_end = match_brace(sep);

            if (n_m >= cap_m) { cap_m = cap_m ? cap_m * 2 : 8; methods = realloc(methods, cap_m * sizeof(MethodRange)); }
            methods[n_m++] = (MethodRange){ j, method_name_idx, open_paren, close_paren, sep, body_end };
            j = body_end + 1;
        }
    }

    emit("};\n\n");

    for (int m = 0; m < n_m; m++) {
        MethodRange *mr = &methods[m];

        /* tipo de retorno */
        for (int x = mr->ret_start; x < mr->method_name_idx; x++) { emit(toks[x].text); emit(" "); }

        /* nome da função livre */
        emit("_"); emit(name); emit("_"); emit(toks[mr->method_name_idx].text); emit("(");

        int ps = mr->open_paren + 1, pe = mr->close_paren;
        int is_void_only = (pe == ps + 1 && is_ident_str(ps, "void"));
        int has_self = (ps + 2 < pe && is_ident_str(ps, "struct") && is_ident_str(ps+1, name) && is_punct_str(ps+2, "*"));

        if (!has_self) {
            emit("struct "); emit(name); emit(" * self");
            if (!is_void_only && ps < pe) emit(", ");
        }
        if (!is_void_only) {
            for (int x = ps; x < pe; x++) { emit(toks[x].text); emit(" "); }
        }
        emit(")\n");

        add_var("self", name, 1);
        process_tokens(mr->body_start, mr->body_end);
        emit_nl();
    }
    free(methods);

    if (is_punct_str(close + 1, ";")) return close + 2;
    return close + 1;
}

static void try_rewrite_call(int i, int end, int *consumed) {
    *consumed = 0;
    if (i + 3 > end) return;
    if (!is_ident(i)) return;
    if (!(is_punct_str(i+1, ".") || is_punct_str(i+1, "->"))) return;
    if (!is_ident(i+2)) return;
    if (!is_punct_str(i+3, "(")) return;

    Var *v = find_var(toks[i].text); if (!v) return;
    StructInfo *si = find_struct(v->type);
    if (!si || !has_method(si, toks[i+2].text)) return;

    int is_arrow = is_punct_str(i+1, "->");
    emit("_"); emit(v->type); emit("_"); emit(toks[i+2].text); emit("(");
    if (is_arrow || v->is_ptr) emit(toks[i].text);
    else { emit("&"); emit(toks[i].text); }
    if (i+4 <= end && !is_punct_str(i+4, ")")) emit(", ");
    *consumed = 4;
}

static void process_tokens(int start, int end) {
    int i = start;
    while (i <= end) {
        if (is_ident_str(i, "struct") && is_ident(i+1) && is_punct_str(i+2, "{")) { i = process_struct(i); continue; }

        if (is_ident_str(i, "struct") && is_ident(i+1)) {
            int j = i + 2, is_ptr = 0;
            if (is_punct_str(j, "*")) { is_ptr = 1; j++; }
            if (is_ident(j)) {
                add_var(toks[j].text, toks[i+1].text, is_ptr);
                for (int k = i; k <= j; k++) { emit(toks[k].text); emit(" "); }
                i = j + 1; continue;
            }
        }

        int consumed;
        try_rewrite_call(i, end, &consumed);
        if (consumed) { i += consumed; continue; }

        emit(toks[i].text);
        if (is_punct_str(i, ";") || is_punct_str(i, "{") || is_punct_str(i, "}")) emit_nl();
        else emit(" ");
        i++;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "uso: %s input.c\n", argv[0]); return 1; }
    FILE *f = fopen(argv[1], "r");
    if (!f) { perror("fopen"); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *src = malloc(sz + 1); fread(src, 1, sz, f); src[sz] = 0; fclose(f);

    tokenize(src);
    process_tokens(0, ntoks - 1);
    return 0;
}