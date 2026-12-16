/*
 * This is free and unencumbered software released into the public domain.
 * 
 * Anyone is free to copy, modify, publish, use, compile, sell, or
 * distribute this software, either in source code form or as a compiled
 * binary, for any purpose, commercial or non-commercial, and by any
 * means.
 * 
 * In jurisdictions that recognize copyright laws, the author or authors
 * of this software dedicate any and all copyright interest in the
 * software to the public domain. We make this dedication for the benefit
 * of the public at large and to the detriment of our heirs and
 * successors. We intend this dedication to be an overt act of
 * relinquishment in perpetuity of all present and future rights to this
 * software under copyright law.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 * 
 * For more information, please refer to <https://unlicense.org/>
 */

/*
 * This is the single c file responsible for running sel programs.
 * Well at least in theory. Sel still depens on nob.
 * I should work on that...
 */

#include <math.h>
#include <stdbool.h>
#include <string.h>
#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "nob.h"

#define STRING_CONTAINS(s, ...) ((__VA_ARGS__) != 0 && strchr(s, __VA_ARGS__))

#define CAT_IMPL(a, b) a##b
#define CAT(a, b) CAT_IMPL(a, b)

#define NS(name, Self) CAT(CAT(Self, _), name)
#define M(name) NS(name, Self)

typedef struct Trace Trace;
#define show_trace(...) do { _show_trace(__VA_ARGS__); exit(1); } while(0)
void _show_trace(Trace *self);

#define PosFmt "%s:%d:%d"
#define PosArg(pos) ((pos).file), ((pos).ln+1), ((pos).col+1)
typedef struct {
    int col, ln;
    const char *file;
    String_View data; // even though it's a string view, it must end with a '\0'
} Position;

typedef struct ObjectKind ObjectKind;
typedef struct Object Object;

typedef struct {
    bool is_literal;
    int max_precision;
    bool non_numeric;
} Formatting;

struct ObjectKind {
    String_View kind_name;
    int __kind_name_id;
    void (*free)(Object *self); 
    void (*check)(Object *self, void *user, void (*check)(void *user, Object *dep));
    void (*repr)(Object *self, Formatting fmt, String_Builder *sb);
    bool (*eq)(Object *self, Object *other);
};

#define ObjectProps struct { ObjectKind *kind; int stamp; }
struct Object { ObjectProps; };

#define StartDef(kind_name_) \
    ObjectKind M(kind); \
    typedef struct Self Self; \
    void M(free)(Self *self); \
    void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)); \
    void M(repr)(Self *self, Formatting fmt, String_Builder *sb); \
    bool M(eq)(Self *self, Self *other); \
    ObjectKind M(kind) = { \
        .kind_name = SVLIT(kind_name_), \
        .__kind_name_id = 0, \
        .free = (void (*)(Object *self)) M(free), \
        .check = (void (*)(Object *self, void *user, void (*check)(void *user, Object *dep))) M(check), \
        .repr = (void (*)(Object *self, Formatting fmt, String_Builder *sb)) M(repr), \
        .eq = (bool (*)(Object *self, Object *other)) M(eq), \
    }; \
    struct Self { union { Object obj; ObjectProps; }

#define Custom }
#define Default }; \
    void M(free)(Self *self) { free(self); } \
    void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) { } \
    enum { M(__force_semicolon) }

void obj_free(Object *self) {
    self->kind->free(self);
}
void obj_check(Object *self, void *user, void (*check)(void *user, Object *dep)) {
    self->kind->check(self, user, check);
}
void obj_repr(Object *self, Formatting fmt, String_Builder *sb) {
    self->kind->repr(self, fmt, sb);
}
bool obj_eq(Object *a, Object *b) {
    return a->kind == b->kind && a->kind->eq(a, b);
}

typedef struct {
    Object **items;
    int count;
    int capacity;
} ObjectList;

typedef struct {
    ObjectList *items;
    int count;
    int capacity;
} Stack;

typedef struct {
    String_View *items;
    int count, capacity;
} SymbolIdDefs;

typedef struct Context Context;

int previous_object_count = 0;
Stack stack = {0};
ObjectList all_objects = {0};
SymbolIdDefs symbol_defs = {0};
Context *global_context = NULL;
struct {
    int count;
    const char **args;
} cli_args;

// do `gc_step()` once `current object count` exceeds `gc object count after previous gc` * `gc_threshold`
float gc_threshold = 1.5;
int gc_min_object_count = 256;

void new_frame(void) { da_append(&stack, (ObjectList) {0}); }
ObjectList pop_frame(void) { return da_pop(&stack); }
ObjectList *frame(void) { return &da_last(&stack); }

void push(Object *obj) { da_append(frame(), obj); }
Object *pop(Position source, Trace *trace);

void track(Object *obj) {
    da_append(&all_objects, obj);
}

int next_stamp(void) {
    static int stamp = 1;
    return stamp++;
}

typedef struct Trace Trace;

void gc_step(Trace *trace);
void gc_check(void *user, Object *obj) {
    assert(obj != NULL);
    int stamp = *(int*) user;
    if (obj->stamp == stamp) return;
    obj->stamp = stamp;
    obj_check(obj, user, gc_check);
}

void gc_monitor(Trace *trace) {
    if (previous_object_count < gc_min_object_count) {
        previous_object_count = gc_min_object_count;
    }
    if (all_objects.count >= previous_object_count * gc_threshold) {
        gc_step(trace);
        previous_object_count = all_objects.count;
    }
}

void *track_new_alloc(int n, ObjectKind *kind) {
    Object *p = malloc(n);
    p->kind = kind;
    track(p);
    return p;
}

void *new_alloc(int n, ObjectKind *kind) {
    void *p = malloc(n);
    memset(p, 0, n);
    ((Object*)p)->kind = kind;
    track(p);
    return p;
}

#define new_alloc(T) ((T*) new_alloc(sizeof(T), &NS(kind, T)))
#define is_instance(T, ...) (((Object*) (__VA_ARGS__))->kind == &NS(kind, T))
// NOTE: you cannot chain these macros after an `else` like a normal if branch
#define if_instance(T, t, ...) T *t = (T*) (__VA_ARGS__); if (is_instance(T, __VA_ARGS__))
#define unless_instance(T, t, ...) T *t = (T*) (__VA_ARGS__); if (!is_instance(T, __VA_ARGS__))

char from_hex_digit(int x) {
    if (x <= 9) return x + '0';
    return x + 'a' - 10;
}

void repr_string(String_View sv, String_Builder *sb) {
    sb_appendf(sb, "\"");
    for (size_t i = 0; i < sv.count; i++) {
        switch (sv.data[i]) {
            case '\0': sb_appendf(sb, "\\0"); break;
            case '\a': sb_appendf(sb, "\\a"); break;
            case '\b': sb_appendf(sb, "\\b"); break;
            case '\e': sb_appendf(sb, "\\e"); break;
            case '\f': sb_appendf(sb, "\\f"); break;
            case '\v': sb_appendf(sb, "\\v"); break;
            case '\n': sb_appendf(sb, "\\n"); break;
            case '\t': sb_appendf(sb, "\\t"); break;
            case '\r': sb_appendf(sb, "\\r"); break;
            case '"': sb_appendf(sb, "\\\""); break;
            case '\\': sb_appendf(sb, "\\\\"); break;
            default: {
                if (' ' <= sv.data[i] && sv.data[i] <= '~') {
                    da_append(sb, sv.data[i]);
                } else {
                    sb_appendf(sb, "\\x%c%c",
                        from_hex_digit((sv.data[i] & 0xf0) >> 4),
                        from_hex_digit(sv.data[i] & 0x0f));
                }
            } break;
        }
    }
    sb_appendf(sb, "\"");
}

#define Self Trap
StartDef("trap");
    int count;
    char data[];
Default;

bool M(eq)(Self *a, Self *b) { return a == b; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "trap(");
    repr_string((String_View) { .count = self->count, .data = self->data }, sb);
    sb_appendf(sb, ")");
}

Self *M(new)(const char *data, int count) {
    Self *self = track_new_alloc(sizeof(Self) + count, &M(kind));
    self->count = count;
    memcpy(&self->data, data, count);
    return self;
}

void M(disarm)(Self *self, Position source, Trace *trace) {
    for (int i = stack.count-1; i >= 0; i--) {
        if (stack.items[i].count == 0) continue;
        void *o = da_last(&stack.items[i]);
        unless_instance(Trap, trap, o) break;
        if (o == self) {
            stack.items[i].count--;
            return;
        }
        nob_log(ERROR, PosFmt": set off trap: %.*s",
            PosArg(source), trap->count, trap->data);
        show_trace(trace);
    }
    nob_log(ERROR, PosFmt": there was no trap to disarm on top of the stack",
        PosArg(source));
    show_trace(trace);
}
#undef Self

Object *pop(Position source, Trace *trace) {
    for (int i = stack.count-1; i >= 0; i--) {
        if (stack.items[i].count == 0) continue;
        Object *o = da_pop(&stack.items[i]);
        unless_instance(Trap, trap, o) return o;
        nob_log(ERROR, PosFmt": set off trap: %.*s", PosArg(source), trap->count, trap->data);
        show_trace(trace);
    }
    nob_log(ERROR, PosFmt": too few items in stack", PosArg(source));
    show_trace(trace);
}

#define Self Nada
StartDef("nada"); Default;

Self *M(new)(void) {
    static Self *self = NULL;
    if (self == NULL) self = new_alloc(Self);
    return self;
}

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "nada");
}

bool M(eq)(Self *a, Self *b) { return true; }
#undef Self

#define Self Bool
StartDef("bool");
    bool value;
Default;

bool M(eq)(Self *a, Self *b) { return a->value == b->value; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "%s", self->value ? "true" : "false");
}

Self *M(new)(bool v) {
    Self *self = new_alloc(Self);
    self->value = v;
    return self;
}
#undef Self

#define Self Int
StartDef("int");
    int value;
Default;

bool M(eq)(Self *a, Self *b) { return a->value == b->value; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "%d", self->value);
}

Self *M(new)(int v) {
    Self *self = new_alloc(Self);
    self->value = v;
    return self;
}
#undef Self

#define Self Float
StartDef("float");
    double value;
Default;

bool M(eq)(Self *a, Self *b) { return a->value == b->value; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "%.*g", (fmt.max_precision == 0 ? 9 : fmt.max_precision), self->value);
    if (floorf(self->value) == self->value && !fmt.non_numeric) {
        sb_appendf(sb, ".0"); // make it clear this is a floating point number
    }
}

Self *M(new)(double v) {
    Self *self = new_alloc(Self);
    self->value = v;
    return self;
}
#undef Self

#define Self Symbol
StartDef("symbol");
    int id;
Default;

bool M(eq)(Self *a, Self *b) { return a->id == b->id; }

Self *M(new)(int symbol) {
    Self *self = new_alloc(Self);
    self->id = symbol;
    return self;
}

int M(find_or_register)(String_View s) {
    for (int i = 0; i < symbol_defs.count; i++) {
        if (!sv_eq(s, symbol_defs.items[i])) continue;
        return i+1;
    }
    da_append(&symbol_defs, s);
    return symbol_defs.count;
}

String_View M(get_string)(int id) {
    return symbol_defs.items[id-1];
}

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, fmt.is_literal ? "'%.*s" : "%.*s", SV_Arg(M(get_string)(self->id)));
}
#undef Self

#define Self String
StartDef("string");
    int count;
    // this can be treated as a c-string since
    // there is a `'\0'` inserted at the end
    // (final `'\0'` byte not included in `count`)
    char data[]; 
Default;

bool M(eq)(Self *a, Self *b) { return a->count == b->count && memcmp(a->data, b->data, a->count) == 0; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    if (fmt.is_literal) {
        repr_string((String_View) { .count = self->count, .data = self->data }, sb);
    } else {
        da_append_many(sb, self->data, self->count);
    }
}

Self *M(new)(const char *data, int count) {
    Self *self = track_new_alloc(sizeof(Self) + count + 1, &M(kind));
    self->count = count;
    memcpy(&self->data, data, count);
    self->data[count] = 0;
    return self;
}

Self *M(c)(const char *cstr) {
    return M(new)(cstr, strlen(cstr));
}

int M(find_first)(Self *self, Self *seq) {
    if (seq->count > self->count) return -1;
    for (int i = 0; i < self->count; i++) {
        if (memcmp(self->data + i, seq->data, seq->count) == 0) {
            return i;
        }
    }
    return -1;
}

int M(find_last)(Self *self, Self *seq) {
    if (seq->count > self->count) return -1;
    for (int i = self->count - seq->count; i >= 0; i--) {
        if (memcmp(self->data + i, seq->data, seq->count) == 0) {
            return i;
        }
    }
    return -1;
}
#undef Self

#define Self List
StartDef("list");
    ObjectList list;
Custom;

bool M(eq)(Self *a, Self *b) { return a == b; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_append(sb, '[');
    for (int i = 0; i < self->list.count; i++) {
        if (i != 0) sb_append(sb, ' ');
        obj_repr(self->list.items[i], fmt, sb);
    }
    sb_append(sb, ']');
}

Self *M(new)(void) { return new_alloc(Self); }

Self *M(from)(ObjectList list) {
    Self *self = M(new)();
    self->list = list;
    return self;
}

void M(append)(Self *self, Object *obj) {
    da_append(&self->list, obj);
}

Object *M(pop)(Self *self, Position source, Trace *trace) {
    if (self->list.count == 0) {
        nob_log(ERROR, PosFmt": tried to pop from empty list", PosArg(source));
        show_trace(trace);
    }
    return da_pop(&self->list);
}

Object **M(index)(Self *self, int idx, Position source, Trace *trace) {
    if (idx < 0 || idx >= self->list.count) {
        nob_log(ERROR, PosFmt": index %d out of range for list of length %d",
            PosArg(source), idx, self->list.count);
        show_trace(trace);
    }
    return &self->list.items[idx];
}

void M(free)(Self *self) {
    da_free(self->list);
    free(self);
}

void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) {
    for (int i = 0; i < self->list.count; i++) {
        check(user, self->list.items[i]);
    }
}
#undef Self

#define Self Tuple
StartDef("tuple");
    int count;
    Object *items[];
Custom;

bool M(eq)(Self *a, Self *b) {
    if (a->count != b->count) return false;
    for (int i = 0; i < a->count; i++) {
        if (!obj_eq(a->items[i], b->items[i])) return false;
    }
    return true;
}

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_append(sb, '(');
    for (int i = 0; i < self->count; i++) {
        if (i != 0) sb_append(sb, ' ');
        obj_repr(self->items[i], fmt, sb);
    }
    sb_append(sb, ')');
}

Self *M(new)(Object **items, int count) {
    Self *self = track_new_alloc(sizeof(Self) + count*sizeof(*self->items), &M(kind));
    self->count = count;
    memcpy(self->items, items, count * sizeof(*self->items));
    return self;
}

Object **M(index)(Self *self, int idx, Position source, Trace *trace) {
    if (idx < 0 || idx >= self->count) {
        nob_log(ERROR, PosFmt": index %d out of range for tuple of length %d",
            PosArg(source), idx, self->count);
        show_trace(trace);
    }
    return &self->items[idx];
}

void M(free)(Self *self) { free(self); }
void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) {
    for (int i = 0; i < self->count; i++) {
        check(user, self->items[i]);
    }
}
#undef Self

typedef struct {
    int name_id;
    Object *value;
    Position source;
    bool constant;
} Variable;

typedef struct {
    Variable *items;
    int count, capacity;
} Variables;

#define Self Context
StartDef("context");
    Self *parent;
    Variables vars;
    bool done;
Custom;

bool M(eq)(Self *a, Self *b) { return a == b; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "context(%p)", self);
}

void M(free)(Self *self) { da_free(self->vars); free(self); }
void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) {
    if (self->parent) check(user, &self->parent->obj);
    for (int i = 0; i < self->vars.count; i++) {
        check(user, self->vars.items[i].value);
    }
}

Self *M(new)(Self *parent) {
    Self *self = new_alloc(Self);
    self->parent = parent;
    return self;
}

Variable *M(var_local)(Self *self, int name_id) {
    for (int i = 0; i < self->vars.count; i++) {
        if (self->vars.items[i].name_id == name_id) {
            return &self->vars.items[i];
        }
    }
    return NULL;
}

Variable *M(var)(Self *self, int name_id) {
    Variable *v = M(var_local)(self, name_id);
    if (v != NULL) {
        return v;
    }
    if (self->parent != NULL) {
        return M(var)(self->parent, name_id);
    }
    return NULL;
}

// returns NULL if successfull, otherwise returns the previous variable definition
Variable *M(def)(Self *self, Variable var) {
    for (int i = 0; i < self->vars.count; i++) {
        if (self->vars.items[i].name_id == var.name_id) {
            return &self->vars.items[i];
        }
    }
    da_append(&self->vars, var);
    return NULL;
}

void M(set)(Self *self, int name_id, Object *value, Position call_site, Trace *trace) {
    Variable *var = M(var)(self, name_id);
    if (var == NULL) {
        M(def)(self, (Variable) { .name_id = name_id, .value = value, .source = call_site });
        return;
    }
    if (var->constant) {
        nob_log(ERROR, PosFmt": tried to assign to a constant previously defined at "PosFmt": '%.*s' ",
            PosArg(call_site), PosArg(var->source), SV_Arg(Symbol_get_string(name_id)));
        show_trace(trace);
    }
    var->value = value;
}
#undef Self

#define Self Trace
StartDef("trace");
    Self *parent;
    Context *context;
    Position call_site;
    int depth;
Custom;

bool M(eq)(Self *a, Self *b) { return a == b; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    sb_appendf(sb, "trace(%p)", self);
}

void M(free)(Self *self) { free(self); }
void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) {
    if (self->parent) check(user, &self->parent->obj);
    check(user, &self->context->obj);
}

Self *M(new)(Self *parent, Context *context, Position call_site) {
    Self *self = new_alloc(Self);
    self->parent = parent;
    self->context = context;
    self->call_site = call_site;
    self->depth = self->parent == NULL ? 0 : self->parent->depth+1;
    return self;
}

void _show_trace(Self *self) {
    if (self == NULL || self->parent == NULL) return;
    printf("    from "PosFmt"\n", PosArg(self->call_site));
    _show_trace(self->parent);
}
#undef Self

#define Self Command
typedef enum {
    M(String),
    M(Symbol),
    M(Int),
    M(Float),
    M(Bool),
    M(Tuple),
    M(List),
    M(Get),
    M(Set),
    M(Invocation),
} M(Kind);

typedef struct Self Self;
typedef struct {
    Self *items;
    int count, capacity;
} M(Body);

typedef struct {
    M(Body) body;
    Position source;
} M(FuncBrace);

typedef struct {
    M(FuncBrace) *items;
    int count, capacity;
} M(FuncBraces);

struct Self {
    M(Kind) kind;
    M(FuncBraces) braces;
    Position source;
    union {
        M(Body) body;
        int i;
        double f;
        bool b;
        String_View s;
    };
};

void M(run)(Self *self, Trace *trace);
#undef Self

#define Self Function
StartDef("function");
    bool is_external;
    union {
        void (*call)(Position call_site, Trace *trace);
        struct {
            Command_Body body;
            Context *parent_context;
            Position source;
        };
    };
Custom;

bool M(eq)(Self *a, Self *b) { return a == b; }

void M(repr)(Self *self, Formatting fmt, String_Builder *sb) {
    if (self->is_external) {
        sb_appendf(sb, "function(<external:%p>)", self->call);
    } else {
        sb_appendf(sb, "function("PosFmt")", PosArg(self->source));
    }
}

Self *M(new)(Command_Body body, Context *parent_context, Position source) {
    Self *self = new_alloc(Self);
    self->body = body;
    self->parent_context = parent_context;
    self->source = source;
    return self;
}

Self *M(external)(void (*call)(Position call_site, Trace *trace)) {
    Self *self = new_alloc(Self);
    self->is_external = true;
    self->call = call;
    return self;
}

void M(free)(Self *self) { free(self); }
void M(check)(Self *self, void *user, void (*check)(void *user, Object *dep)) {
    if (!self->is_external) check(user, &self->parent_context->obj);
}

void M(run)(Self *self, Position call_site, Trace *trace) {
    gc_monitor(trace);
    if (self->is_external) {
        self->call(call_site, trace);
        return;
    }
    if (trace->depth >= 1000) {
        nob_log(ERROR, PosFmt": recursion limit exceeded", PosArg(call_site));
        show_trace(trace);
    }
    for (int i = 0; i < self->body.count && !trace->context->done; i++) {
        Command_run(&self->body.items[i], trace);
    }
}

void M(call)(Self *self, Position call_site, Trace *trace) {
    if (!self->is_external) {
        trace = Trace_new(trace, Context_new(self->parent_context), call_site);
    }
    M(run)(self, call_site, trace);
}
#undef Self

void gc_step(Trace *trace) {
    int stamp = next_stamp();
    
    if (trace) obj_check(&trace->obj, &stamp, gc_check);
    
    for (int i = 0; i < stack.count; i++) {
        for (int j = 0; j < stack.items[i].count; j++) {
            obj_check(stack.items[i].items[j], &stamp, gc_check);
        }
    }
    
    for (int i = 0; i < all_objects.count; i++) {
        Object *obj;
    again:
        obj = all_objects.items[i];
        if (obj->stamp == stamp || obj->kind == &Nada_kind) continue;
        obj_free(obj);
        all_objects.count--;
        if (i < all_objects.count) {
            all_objects.items[i] = all_objects.items[all_objects.count];
            goto again;
        }
    }
}

#define Self Command
void M(run)(Self *self, Trace *trace) {
    Position call_site = self->source;
    Context *ctx = trace->context;
    for (int i = self->braces.count-1; i >= 0; i--) {
        push(&Function_new(self->braces.items[i].body, ctx, self->braces.items[i].source)->obj);
    }
    switch (self->kind) {
        case M(String): {
            push(&String_new(self->s.data, self->s.count)->obj);
        } break;
        case M(Symbol): {
            push(&Symbol_new(self->i)->obj);
        } break;
        case M(Int): {
            push(&Int_new(self->i)->obj);
        } break;
        case M(Float): {
            push(&Float_new(self->f)->obj);
        } break;
        case M(Bool): {
            push(&Bool_new(self->b)->obj);
        } break;
        case M(Tuple): {
            new_frame();
            for (int i = 0; i < self->body.count && !ctx->done; i++) {
                M(run)(&self->body.items[i], trace);
            }
            ObjectList l = pop_frame();
            push(&Tuple_new(l.items, l.count)->obj);
            da_free(l);
        } break;
        case M(List): {
            new_frame();
            for (int i = 0; i < self->body.count && !ctx->done; i++) {
                M(run)(&self->body.items[i], trace);
            }
            ObjectList l = pop_frame();
            push(&List_from(l)->obj);
        } break;
        case M(Invocation): {
            Variable *var = Context_var(ctx, self->i);
            if (var == NULL) {
                nob_log(ERROR, PosFmt": undeclared function: '"SV_Fmt"'", PosArg(call_site), SV_Arg(Symbol_get_string(self->i)));
                show_trace(trace);
            }
            unless_instance(Function, f, var->value) {
                nob_log(ERROR, PosFmt": tried to invoke '"SV_Fmt"', but it's value was not a function", PosArg(call_site), SV_Arg(Symbol_get_string(self->i)));
                show_trace(trace);
            }
            Function_call(f, call_site, trace);
        } break;
        case M(Get): {
            Variable *var = Context_var(ctx, self->i);
            if (var == NULL) {
                nob_log(ERROR, PosFmt": undeclared variable: '"SV_Fmt"'", PosArg(call_site), SV_Arg(Symbol_get_string(self->i)));
                show_trace(trace);
            }
            push(var->value);
        } break;
        case M(Set): {
            Context_set(ctx, self->i, pop(call_site, trace), call_site, trace);
        } break;
    }
}
#undef Self

int kind_name_id(ObjectKind *kind) {
    if (kind->__kind_name_id == 0) {
        kind->__kind_name_id = Symbol_find_or_register(kind->kind_name);
    }
    return kind->__kind_name_id;
}

#define Self Context
void M(put_function)(Self *self, const char *name, void (*impl)(Position call_site, Trace *trace)) {
    M(def)(self, (Variable) {
        .name_id = Symbol_find_or_register(sv_from_cstr(name)),
        .value = &Function_external(impl)->obj,
        .source = {0},
    });
}
#undef Self

#define WHITESPACE " \t\n"
#define DIGITS "0123456789"
#define CLOSING_BRACES "})]"
#define ALNUM DIGITS "_-." \
    "abcdefghijklmnopqrstuvwxyz" \
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define SYMBOLS "`~!@%^&*-=+\\|:;<>,./?$"

void Position_step(Position *self) {
    if (*self->data.data == 0) {
        return;
    }
    self->col++;
    if (*self->data.data == '\n') {
        self->col = 0;
        self->ln++;
    }
    sv_chop_left(&self->data, 1);
}

void Position_skip_whitespace(Position *self) {
    for (;;) {
        if (STRING_CONTAINS(WHITESPACE, *self->data.data)) {
            Position_step(self);
            continue;
        }
        if (*self->data.data == '#') {
            while (*self->data.data && *self->data.data != '\n') Position_step(self);
            continue;
        }
        return;
    }
}

int to_hex_digit(char c) {
    if ('0' <= c && c <= '9') {
        return c - '0';
    }
    if ('a' <= c && c <= 'f') {
        return c - 'a' + 10;
    }
    if ('A' <= c && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool next_command(Position *pos, Command_Body *body, Trace *trace) {
    Position_skip_whitespace(pos);
    Position start = *pos;
    if (STRING_CONTAINS(CLOSING_BRACES, *pos->data.data)) return false;
    if (!*pos->data.data) return false;
    
    if (*pos->data.data == '\'') {
        Position_step(pos);
        String_View symbol = { .count = 0, .data = pos->data.data };
        if (STRING_CONTAINS(ALNUM SYMBOLS, *pos->data.data)) {
            while (STRING_CONTAINS(ALNUM SYMBOLS, *pos->data.data)) {
                Position_step(pos);
                // is this bad? this is probably bad, right?
                // but it's so convenient...
                symbol.count++;
            }
        }
        if (symbol.count == 0) {
            nob_log(ERROR, PosFmt": symbol without characters", PosArg(start));
            show_trace(trace);
        }
        da_append(body, ((Command) {
            .kind = Command_Symbol,
            .i = Symbol_find_or_register(symbol),
            .source = start,
        }));
        return true;
    }
    
    if (STRING_CONTAINS(ALNUM SYMBOLS, *pos->data.data)) {
        bool is_valid_number = true;
        bool num_is_floating_point = false;
        String_View symbol = { .count = 0, .data = pos->data.data };
        if (STRING_CONTAINS(ALNUM SYMBOLS, *pos->data.data)) {
            while (STRING_CONTAINS(ALNUM SYMBOLS, *pos->data.data)) {
                if (symbol.count == 0 && *pos->data.data == '-') {
                    goto business_as_usual;
                }
                if (*pos->data.data == '.' && !num_is_floating_point) {
                    num_is_floating_point = true;
                    goto business_as_usual;
                }
                if (STRING_CONTAINS(DIGITS, *pos->data.data)) {
                    goto business_as_usual;
                }
                is_valid_number = false;
business_as_usual:
                Position_step(pos);
                symbol.count++;
            }
        }

        if (sv_eq(symbol, SVLIT("-.")) || sv_eq(symbol, SVLIT("-")) || sv_eq(symbol, SVLIT("."))) {
            is_valid_number = false;
        }
        
        if (is_valid_number) {
            if (num_is_floating_point) {
                da_append(body, ((Command) {
                    .kind = Command_Float,
                    .f = strtod(symbol.data, NULL),
                    .source = start,
                    .braces = {0},
                }));
            } else {
                da_append(body, ((Command) {
                    .kind = Command_Int,
                    .i = strtol(symbol.data, NULL, 10),
                    .source = start,
                    .braces = {0},
                }));
            }
            return true;
        }
        
        if (STRING_CONTAINS("$=", *symbol.data) && symbol.count != 1) {
            char c = *symbol.data;
            sv_chop_left(&symbol, 1);
            da_append(body, ((Command) {
                .kind = c == '$' ? Command_Get : Command_Set,
                .braces = {0},
                .source = start,
                .i = Symbol_find_or_register(symbol),
            }));
            return true;
        }
        
        da_append(body, ((Command) {
            .braces = {0},
            .kind = Command_Invocation,
            .source = start,
            .i = Symbol_find_or_register(symbol),
        }));
        return true;
    }
    
    if (*pos->data.data == '{') {
        if (body->count == 0) {
            nob_log(ERROR, PosFmt": functions must be preceded by a command", PosArg(*pos));
            show_trace(trace);
        }
        if (da_last(body).kind == Command_Symbol) {
            nob_log(WARNING, PosFmt": trying to pass a function to a symbol; did you forget a 'def'?", PosArg(*pos));
        }
        Position_step(pos);
        Command_Body fn_body = {0};
        while (next_command(pos, &fn_body, trace));
        if (*pos->data.data != '}') {
            nob_log(ERROR, PosFmt": expected '}' to close matching '{' at "PosFmt, PosArg(*pos), PosArg(start));
            show_trace(trace);
        }
        Position_step(pos);
        da_append(&da_last(body).braces, ((Command_FuncBrace) { .source = start, .body = fn_body }));
        return true;
    }
    
    if (*pos->data.data == '(') {
        Position_step(pos);
        Command_Body fn_body = {0};
        while (next_command(pos, &fn_body, trace));
        if (*pos->data.data != ')') {
            nob_log(ERROR, PosFmt": expected ')' to close matching '(' at "PosFmt, PosArg(*pos), PosArg(start));
            show_trace(trace);
        }
        Position_step(pos);
        da_append(body, ((Command) { .kind = Command_Tuple, .body = fn_body, .source = start }));
        return true;
    }

    if (*pos->data.data == '[') {
        Position_step(pos);
        Command_Body fn_body = {0};
        while (next_command(pos, &fn_body, trace));
        if (*pos->data.data != ']') {
            nob_log(ERROR, PosFmt": expected ']' to close matching '[' at "PosFmt, PosArg(*pos), PosArg(start));
            show_trace(trace);
        }
        Position_step(pos);
        da_append(body, ((Command) { .kind = Command_List, .body = fn_body, .source = start }));
        return true;
    }
    
    if (*pos->data.data == '\"') {
        Position_step(pos);
        String_Builder sb = {0};
        for (;;) {
            if (*pos->data.data == 0 || *pos->data.data == '\n') {
                nob_log(ERROR, PosFmt": unclosed string", PosArg(*pos));
                show_trace(trace);
            }
            if (*pos->data.data == '\"') {
                break;
            }
            if (*pos->data.data != '\\') {
                da_append(&sb, *pos->data.data);
                Position_step(pos);
                continue;
            }
            
            Position escape_start = *pos;
            Position_step(pos);
            char c = *pos->data.data;
            Position_step(pos);
            switch (c) {
                case 0: case '\n': {
                    nob_log(ERROR, PosFmt": unclosed string", PosArg(*pos));
                    show_trace(trace);
                }
                case '\\': case '\'': case '"': da_append(&sb, c); break;
                case '0': da_append(&sb, 0); break;
                case 'a': da_append(&sb, '\a'); break;
                case 'b': da_append(&sb, '\b'); break;
                case 'e': da_append(&sb, '\e'); break;
                case 'f': da_append(&sb, '\f'); break;
                case 'v': da_append(&sb, '\v'); break;
                case 'n': da_append(&sb, '\n'); break;
                case 't': da_append(&sb, '\t'); break;
                case 'r': da_append(&sb, '\r'); break;
                case 'x': {
                    if (*pos->data.data == 0 || *pos->data.data == '\n') {
                        nob_log(ERROR, PosFmt": unclosed string", PosArg(*pos));
                        show_trace(trace);
                    }
                    char a = *pos->data.data;
                    Position_step(pos);
                    if (*pos->data.data == 0 || *pos->data.data == '\n') {
                        nob_log(ERROR, PosFmt": unclosed string", PosArg(*pos));
                        show_trace(trace);
                    }
                    char b = *pos->data.data;
                    Position_step(pos);
                    int d1 = to_hex_digit(a);
                    int d2 = to_hex_digit(b);
                    if (d1 == -1 || d2 == -2) {
                        nob_log(ERROR, PosFmt": '\\x' expects 2 hex digits", PosArg(escape_start));
                        show_trace(trace);
                    }
                    da_append(&sb, (d1<<4)|d2);
                } break;
                default: {
                    nob_log(ERROR, PosFmt": invalid escape: '\\%c'", PosArg(*pos), c);
                    show_trace(trace);
                }
            }
        }
        Position_step(pos);
        da_append(body, ((Command) { .kind = Command_String, .s = sb_to_sv(sb), .source = start }));
        return true;
    }

    nob_log(ERROR, PosFmt": illegal character: '%c'", PosArg(start), *pos->data.data);
    show_trace(trace);
}

#define SIMPLE_ARITH_FN(name, op_name, int_op, float_op, for_int, for_float) \
void name(Position call_site, Trace *trace) { \
    Object *b = pop(call_site, trace); \
    Object *a = pop(call_site, trace); \
    if (is_instance(Int, a)) { \
        if (is_instance(Int, b)) { \
            push(&for_int(int_op(((Int*)a)->value, ((Int*)b)->value))->obj); return; \
        } else if (is_instance(Float, b)) { \
            push(&for_float(float_op(((Int*)a)->value, ((Float*)b)->value))->obj); return; \
        } \
    } else if (is_instance(Float, a)) { \
        if (is_instance(Int, b)) { \
            push(&for_float(float_op(((Float*)a)->value, ((Int*)b)->value))->obj); return; \
        } else if (is_instance(Float, b)) { \
            push(&for_float(float_op(((Float*)a)->value, ((Float*)b)->value))->obj); return; \
        } \
    } \
    nob_log(ERROR, PosFmt": cannot apply operation '" op_name "' on types '%.*s' and '%.*s'", \
        PosArg(call_site), \
        SV_Arg(a->kind->kind_name), \
        SV_Arg(b->kind->kind_name)); \
    show_trace(trace); \
}

#define BINOP(n, o) int CAT(i, n) (int a, int b) { return a o b; } double CAT(d, n) (double a, double b) { return a o b; }

BINOP(add, +); SIMPLE_ARITH_FN(f_add, "+", iadd, dadd, Int_new, Float_new);
BINOP(sub, -); SIMPLE_ARITH_FN(f_sub, "-", isub, dsub, Int_new, Float_new);
BINOP(mul, *); SIMPLE_ARITH_FN(f_mul, "*", imul, dmul, Int_new, Float_new);
BINOP(div, /); SIMPLE_ARITH_FN(f_div, "/", idiv, ddiv, Float_new, Float_new);

int flrdiv(double a, double b) { return (int) (a / b); }
SIMPLE_ARITH_FN(f_flrdiv, "//", idiv, flrdiv, Int_new, Int_new);

int imod(int a, int b) { return a - (a / b) * b; }
double flrmod(double a, double b) { return a - floor(a / b) * b; }
SIMPLE_ARITH_FN(f_mod, "%%", imod, flrmod, Int_new, Float_new);

void f_noop(Position call_site, Trace *trace) { }

void f_string(Position call_site, Trace *trace) {
    static String_Builder sb = {0};
    sb.count = 0;
    Object *x = pop(call_site, trace);
    obj_repr(x, (Formatting) { .is_literal = false }, &sb);
    String *s = String_new(sb.items, sb.count);
    push(&s->obj);
}

void f_dump(Position call_site, Trace *trace) {
    static String_Builder sb = {0};
    sb.count = 0;
    Object *x = pop(call_site, trace);
    obj_repr(x, (Formatting) { .is_literal = true }, &sb);
    printf("%.*s\n", SV_Arg(sb_to_sv(sb)));
}

void f_print(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    printf("%.*s", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_println(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    printf("%.*s\n", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_printerr(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    fprintf(stderr, "%.*s", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_printerrln(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    fprintf(stderr, "%.*s\n", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_info(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    nob_log(INFO, "%.*s", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_warn(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    nob_log(WARNING, "%.*s", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_error(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, string, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    nob_log(ERROR, "%.*s", SV_Arg(((String_View) { .count = string->count, .data = string->data })));
}

void f_set(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace);
    unless_instance(Symbol, symbol, a) {
        nob_log(ERROR, PosFmt": expected 'symbol', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    Context_set(trace->context, symbol->id, pop(call_site, trace), call_site, trace);
}

void f_def(Position call_site, Trace *trace) {
    Object *v = pop(call_site, trace);
    Object *a = pop(call_site, trace);
    unless_instance(Symbol, symbol, a) {
        nob_log(ERROR, PosFmt": expected 'symbol', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    Variable *var = Context_def(trace->context, (Variable) {
        .constant = true,
        .name_id = symbol->id,
        .source = call_site,
        .value = v,
    });
    if (var) {
        nob_log(ERROR, PosFmt": constant '%.*s' already defined at "PosFmt,
            PosArg(call_site),
            SV_Arg(Symbol_get_string(var->name_id)),
            PosArg(var->source));
        show_trace(trace);
    }
}

void f_let(Position call_site, Trace *trace) {
    Object *v = pop(call_site, trace);
    Object *a = pop(call_site, trace);
    unless_instance(Symbol, symbol, a) {
        nob_log(ERROR, PosFmt": expected 'symbol', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    Context_def(trace->context, (Variable) {
        .constant = false,
        .name_id = symbol->id,
        .source = call_site,
        .value = v,
    });
}

void f_get(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace);
    unless_instance(Symbol, symbol, a) {
        nob_log(ERROR, PosFmt": expected 'symbol', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    Variable *var = Context_var(trace->context, symbol->id);
    if (var == NULL) {
        nob_log(ERROR, PosFmt": undeclared variable: '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    push(var->value);
}

void f_curr_trace(Position call_site, Trace *trace) {
    push(&trace->obj);
}

void f_trace_parent(Position call_site, Trace *call_trace) {
    Object *a = pop(call_site, call_trace);
    unless_instance(Trace, trace, a) {
        nob_log(ERROR, PosFmt": expected 'trace', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    push(trace->parent ? &trace->parent->obj : &Nada_new()->obj);
}

void f_trace_context(Position call_site, Trace *call_trace) {
    Object *a = pop(call_site, call_trace);
    unless_instance(Trace, trace, a) {
        nob_log(ERROR, PosFmt": expected 'trace', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    push(&trace->context->obj);
}

void f_context_parent(Position call_site, Trace *call_trace) {
    Object *a = pop(call_site, call_trace);
    unless_instance(Context, ctx, a) {
        nob_log(ERROR, PosFmt": expected 'context', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(call_trace);
    }
    push(ctx->parent ? &ctx->parent->obj : &Nada_new()->obj);
}

void f_set_context_parent(Position call_site, Trace *call_trace) {
    Object *a = pop(call_site, call_trace);
    unless_instance(Context, ctx, a) {
        nob_log(ERROR, PosFmt": expected 'context', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(call_trace);
    }
    a = pop(call_site, call_trace);
    unless_instance(Context, parent, a) {
        if_instance(Nada, nada, a) {
            (void) nada;
            ctx->parent = NULL;
            return;
        }
        nob_log(ERROR, PosFmt": expected 'context', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(call_trace);
    }
    ctx->parent = parent;
}

void f_in_context(Position call_site, Trace *call_trace) {
    Object *a;
    
    a = pop(call_site, call_trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function' for second argument, got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(call_trace);
    }
    
    a = pop(call_site, call_trace); unless_instance(Context, ctx, a) {
        nob_log(ERROR, PosFmt": expected 'context' for first argument, got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(call_trace);
    }

    Trace *child_trace = Trace_new(call_trace, ctx, call_site);
    Function_run(f, call_site, child_trace);
}

void f_iter_i(Position call_site, Trace *trace) {
    Object *a;
    a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function' for second argument, got '%.*s'",
            PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    a = pop(call_site, trace);
    if_instance(List, list, a) {
        for (int i = 0; i < list->list.count; i++) {
            push(list->list.items[i]);
            push(&Int_new(i)->obj);
            Function_call(f, call_site, trace);
        }
        return;
    }
    if_instance(Tuple, tup, a) {
        for (int i = 0; i < tup->count; i++) {
            push(tup->items[i]);
            push(&Int_new(i)->obj);
            Function_call(f, call_site, trace);
        }
        return;
    }
    if_instance(String, str, a) {
        for (int i = 0; i < str->count; i++) {
            push(&String_new(&str->data[i], 1)->obj);
            push(&Int_new(i)->obj);
            Function_call(f, call_site, trace);
        }
        return;
    }
    
    nob_log(ERROR, PosFmt": expected 'tuple', 'list' or 'string' for first argument, got '%.*s'",
        PosArg(call_site), SV_Arg(a->kind->kind_name));
    show_trace(trace);
}

void f_iter(Position call_site, Trace *trace) {
    Object *a;
    a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function' for second argument, got '%.*s'",
            PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    a = pop(call_site, trace);
    if_instance(List, list, a) {
        for (int i = 0; i < list->list.count; i++) {
            push(list->list.items[i]);
            Function_call(f, call_site, trace);
        }
        return;
    }
    if_instance(Tuple, tup, a) {
        for (int i = 0; i < tup->count; i++) {
            push(tup->items[i]);
            Function_call(f, call_site, trace);
        }
        return;
    }
    if_instance(String, str, a) {
        for (int i = 0; i < str->count; i++) {
            push(&String_new(&str->data[i], 1)->obj);
            Function_call(f, call_site, trace);
        }
        return;
    }
    
    nob_log(ERROR, PosFmt": expected 'tuple', 'list' or 'string' for first argument, got '%.*s'",
        PosArg(call_site), SV_Arg(a->kind->kind_name));
    show_trace(trace);
}

void f_argv(Position call_site, Trace *trace) {
    for (int i = 0; i < cli_args.count; i++) {
        push(&String_new(cli_args.args[i], strlen(cli_args.args[i]))->obj);
    }
}

void f_idx(Position call_site, Trace *trace) {
    Object *a;
    a = pop(call_site, trace); unless_instance(Int, i, a) {
        nob_log(ERROR, PosFmt": expected 'int' for second argument, got '%.*s'",
            PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    a = pop(call_site, trace);
    if_instance(List, list, a) {
        if (i->value < 0 || i->value >= list->list.count) {
            nob_log(ERROR, PosFmt": index '%d' outside of range for list of length '%d'",
                PosArg(call_site), i->value, list->list.count);
            show_trace(trace);
        }
        push(list->list.items[i->value]);
        return;
    }
    if_instance(Tuple, tup, a) {
        if (i->value < 0 || i->value >= tup->count) {
            nob_log(ERROR, PosFmt": index '%d' outside of range for list of length '%d'",
                PosArg(call_site), i->value, tup->count);
            show_trace(trace);
        }
        push(tup->items[i->value]);
        return;
    }
    if_instance(String, str, a) {
        if (i->value < 0 || i->value >= str->count) {
            nob_log(ERROR, PosFmt": index '%d' outside of range for list of ngth '%d'",
                PosArg(call_site), i->value, str->count);
            show_trace(trace);
        }
        push(&String_new(&str->data[i->value], 1)->obj);
        return;
    }
    
    nob_log(ERROR, PosFmt": expected 'tuple', 'list' or 'string' for first argument, got '%.*s'",
        PosArg(call_site), SV_Arg(a->kind->kind_name));
    show_trace(trace);
}

void f_symbol(Position call_site, Trace *trace) {
    f_string(call_site, trace);
    String *s = (String*) pop(call_site, trace);
    push(&Symbol_new(Symbol_find_or_register((String_View) { .count = s->count, .data = s->data }))->obj);
}

void f_len(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace);
    if_instance(List, list, a) {
        push(&Int_new(list->list.count)->obj);
        return;
    }
    if_instance(Tuple, tup, a) {
        push(&Int_new(tup->count)->obj);
        return;
    }
    if_instance(String, str, a) {
        push(&Int_new(str->count)->obj);
        return;
    }
    
    nob_log(ERROR, PosFmt": expected 'tuple', 'list' or 'string' for first argument, got '%.*s'",
        PosArg(call_site), SV_Arg(a->kind->kind_name));
    show_trace(trace);
}

void f_exit(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(Int, i, a) {
        nob_log(ERROR, PosFmt": expected 'int', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    exit(i->value);
}

void f_cmd(Position call_site, Trace *trace) {
    static Cmd cmd = {0};
    cmd.count = 0;
    Object *a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    new_frame();
    Function_call(f, call_site, trace);
    ObjectList list = pop_frame();
    
    for (int i = 0; i < list.count; i++) {
        Object *a = list.items[i]; unless_instance(String, s, a) {
            nob_log(ERROR, PosFmt": expected only values of type 'string', got '%.*s' at index '%d'",
                PosArg(call_site), SV_Arg(a->kind->kind_name), i);
            show_trace(trace);
        }
        da_append(&cmd, s->data);
    }
    
    push(&Bool_new(cmd_run(&cmd))->obj);
    da_free(list);
}

void f_tern(Position call_site, Trace *trace) {
    Object *if_false = pop(call_site, trace);
    Object *if_true = pop(call_site, trace);
    Object *a = pop(call_site, trace); unless_instance(Bool, b, a) {
        nob_log(ERROR, PosFmt": expected 'bool', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    push(b->value ? if_true : if_false);
}

void f_true(Position call_site, Trace *trace) { push(&Bool_new(true)->obj); }
void f_false(Position call_site, Trace *trace) { push(&Bool_new(false)->obj); }
void f_nada(Position call_site, Trace *trace) { push(&Nada_new()->obj); }

void f_range(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function' for second argument, got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    a = pop(call_site, trace); unless_instance(Int, n, a) {
        nob_log(ERROR, PosFmt": expected 'int' for first argument, got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    for (int i = 0; i < n->value; i++) {
        push(&Int_new(i)->obj);
        Function_call(f, call_site, trace);
    }
}

void f_return(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(Trace, final_trace, a) {
        nob_log(ERROR, PosFmt": expected 'trace', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    for (Trace *t = trace; t != NULL; t = t->parent) {
        t->context->done = true;
        if (t == final_trace) return;
    }
    nob_log(ERROR, PosFmt": given trace was not in function stack", PosArg(call_site));
    show_trace(trace);
}

void f_load(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(String, path, a) {
        nob_log(ERROR, PosFmt": expected 'string', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    const char *file_name = path->data;
    String_Builder sb = {0};
    if (!read_entire_file(file_name, &sb)) show_trace(trace);
    da_append(&sb, 0);

    Command_Body program = {0};
    Position start = { .file = file_name, .data = sb_to_sv(sb) };
    {
        Position position = start;
        while (next_command(&position, &program, trace));
        assert(!*position.data.data);
    }
    
    Function *function = Function_new(program, global_context, start);
    Trace *trace2 = Trace_new(trace, global_context, start);
    Function_run(function, start, trace2);
}

void f_join(Position call_site, Trace *trace) {
    static String_Builder sb = {0};
    sb.count = 0;
    Object *a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    
    new_frame();
    Function_call(f, call_site, trace);
    ObjectList list = pop_frame();
    
    
    for (int i = 0; i < list.count; i++) {
        Object *a = list.items[i]; unless_instance(String, s, a) {
            nob_log(ERROR, PosFmt": expected only values of type 'string', got '%.*s' at index '%d'",
                PosArg(call_site), SV_Arg(a->kind->kind_name), i);
            show_trace(trace);
        }
        da_append_many(&sb, s->data, s->count);
    }
    
    push(&String_new(sb.items, sb.count)->obj);
    da_free(list);
}

void f_eq(Position call_site, Trace *trace) {
    push(&Bool_new(obj_eq(pop(call_site, trace), pop(call_site, trace)))->obj);
}

bool ilt(int a, int b) { return a < b; }
bool igt(int a, int b) { return a > b; }
bool ilte(int a, int b) { return a <= b; }
bool igte(int a, int b) { return a >= b; }
bool flt(double a, double b) { return a < b; }
bool fgt(double a, double b) { return a > b; }
bool flte(double a, double b) { return a <= b; }
bool fgte(double a, double b) { return a >= b; }
SIMPLE_ARITH_FN(f_lt, "<", ilt, flt, Bool_new, Bool_new);
SIMPLE_ARITH_FN(f_lte, "<=", ilte, flt, Bool_new, Bool_new);
SIMPLE_ARITH_FN(f_gt, ">", igt, flt, Bool_new, Bool_new);
SIMPLE_ARITH_FN(f_gte, ">=", igte, flt, Bool_new, Bool_new);

void f_var_exists(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(Symbol, s, a) {
        nob_log(ERROR, PosFmt": expected 'symbol', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    push(&Bool_new(Context_var_local(trace->context, s->id) != NULL)->obj);
}

void f_repeat(Position call_site, Trace *trace) {
    Object *a = pop(call_site, trace); unless_instance(Function, f, a) {
        nob_log(ERROR, PosFmt": expected 'function', got '%.*s'", PosArg(call_site), SV_Arg(a->kind->kind_name));
        show_trace(trace);
    }
    while (!trace->context->done) {
        Function_call(f, call_site, trace);
    }
}

int main(int argc, const char **argv) {
    assert(argc >= 2);
    
    Context *ctx = Context_new(NULL);
    global_context = ctx;
    
    Context_put_function(ctx, "argv", f_argv);
    Context_put_function(ctx, "exit", f_exit);
    Context_put_function(ctx, "cmd", f_cmd);
    Context_put_function(ctx, "load", f_load);
    
    Context_put_function(ctx, "true", f_true);
    Context_put_function(ctx, "false", f_false);
    Context_put_function(ctx, "nada", f_nada);
    
    Context_put_function(ctx, "dump", f_dump);
    Context_put_function(ctx, "print", f_print);
    Context_put_function(ctx, "println", f_println);
    Context_put_function(ctx, "printerr", f_printerr);
    Context_put_function(ctx, "printerrln", f_printerrln);
    Context_put_function(ctx, "info", f_info);
    Context_put_function(ctx, "warn", f_warn);
    Context_put_function(ctx, "error", f_error);
    
    Context_put_function(ctx, "curr-trace", f_curr_trace);
    Context_put_function(ctx, "trace-parent", f_trace_parent);
    Context_put_function(ctx, "trace-context", f_trace_context);
    Context_put_function(ctx, "context-parent", f_context_parent);
    Context_put_function(ctx, "set-context-parent", f_set_context_parent);
    Context_put_function(ctx, "in-context", f_in_context);
    Context_put_function(ctx, "var-exists", f_var_exists);
    Context_put_function(ctx, "def", f_def);
    Context_put_function(ctx, "let", f_let);
    
    Context_put_function(ctx, "string", f_string);
    Context_put_function(ctx, "symbol", f_symbol);
    Context_put_function(ctx, "join", f_join);
    
    Context_put_function(ctx, "set", f_set);
    Context_put_function(ctx, "get", f_get);
    
    Context_put_function(ctx, ".", f_noop);
    Context_put_function(ctx, "return", f_return);
    Context_put_function(ctx, "?", f_tern);
    Context_put_function(ctx, "repeat", f_repeat);
    
    Context_put_function(ctx, "<::>", f_iter_i);
    Context_put_function(ctx, "::", f_iter);
    Context_put_function(ctx, "<>", f_range);
    Context_put_function(ctx, "len", f_len);
    Context_put_function(ctx, "idx", f_idx);
    
    Context_put_function(ctx, "+", f_add);
    Context_put_function(ctx, "-", f_sub);
    Context_put_function(ctx, "*", f_mul);
    Context_put_function(ctx, "/", f_div);
    Context_put_function(ctx, "//", f_flrdiv);
    Context_put_function(ctx, "%", f_mod);
    
    Context_put_function(ctx, "eq", f_eq);
    Context_put_function(ctx, "<", f_lt);
    Context_put_function(ctx, "<=", f_lte);
    Context_put_function(ctx, ">", f_gt);
    Context_put_function(ctx, ">=", f_gte);
    
    cli_args.count = argc-2;
    cli_args.args = argv+2;
    
    const char *file_name = argv[1];
    String_Builder sb = {0};
    if (!read_entire_file(file_name, &sb)) return 1;
    da_append(&sb, 0);
    
    Command_Body program = {0};
    Position start = { .file = file_name, .data = sb_to_sv(sb) };
    {
        Position position = start;
        while (next_command(&position, &program, NULL));
        assert(!*position.data.data);
    }
    
    new_frame();
    Function *function = Function_new(program, ctx, start);
    Trace *trace = Trace_new(NULL, ctx, start);
    Function_run(function, start, trace);
    da_free(pop_frame());
    
    gc_step(NULL);
    return 0;
}
