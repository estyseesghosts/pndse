/*
 * layout_search.c: how many instruction cache misses does a function order
 * cost, and which order costs fewer? Host tool; hot_order.py drives it.
 *
 *   layout_search SECTIONS counts TRACE...
 *   layout_search SECTIONS score ORDER TRACE...
 *   layout_search SECTIONS search ORDER SECONDS SEED TRACE...
 *
 * SECTIONS has one linked code section a line, "address size" in hex, sorted
 * by address; a section's index is its line number from 0. Section 0 is the
 * startup code and never moves. ORDER lists the indices to place after it.
 * A TRACE is one picture's execution: little-endian 32-bit pairs of the
 * address and the instruction count of each straight run.
 *
 * The cache is the ARM11 MPCore's: 16 KiB, 4 ways, 32-byte lines (coffeepot
 * ctr/engineering/cpu-optimization.md). The console's replacement policy is
 * not known, so every score is the mean of random and round-robin.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CACHE_SETS 128u
#define CACHE_WAYS 4u
#define LINE_SHIFT 5u
#define NO_LINE UINT32_MAX
#define POLICIES 2u
#define SECTION_ALIGN 4u
/* The longest group of neighbours the search moves at once. */
#define MOVE_MAX 6u

typedef struct section {
    uint32_t address;
    uint32_t size_bytes;
} section;

typedef struct trace {
    uint32_t *words; /* address, count, address, count, ... */
    size_t count;
} trace;

typedef struct layout {
    section *sections;
    size_t section_count;
    int32_t *shift; /* per instruction word of the image: new address - old */
    size_t word_count;
    trace *traces;
    size_t trace_count;
} layout;

typedef struct order {
    uint32_t *index;
    size_t count;
} order;

typedef struct cache {
    uint32_t line[CACHE_SETS][CACHE_WAYS];
    uint32_t next_way[CACHE_SETS];
    uint32_t lfsr;
    bool random;
} cache;

static void fail(const char *what, const char *detail) {
    fprintf(stderr, "layout_search: %s: %s\n", what, detail);
    exit(EXIT_FAILURE);
}

static void *allocate(size_t count, size_t size_bytes) {
    void *memory = calloc(count != 0 ? count : 1, size_bytes);

    if (memory == NULL) {
        fail("out of memory", "calloc");
    }
    return memory;
}

/* ---------------------------------------------------------------- input */

static void read_sections(layout *l, const char *path) {
    FILE *file = fopen(path, "r");
    size_t capacity = 1024;
    section s;

    if (file == NULL) {
        fail("cannot open", path);
    }
    l->sections = allocate(capacity, sizeof(*l->sections));
    while (fscanf(file, "%x %x", &s.address, &s.size_bytes) == 2) {
        if (l->section_count == capacity) {
            capacity *= 2;
            l->sections = realloc(l->sections, capacity * sizeof(*l->sections));
            if (l->sections == NULL) {
                fail("out of memory", path);
            }
        }
        if (l->section_count > 0 && s.address < l->sections[l->section_count - 1].address) {
            fail("sections are not sorted by address", path);
        }
        l->sections[l->section_count++] = s;
    }
    fclose(file);
    if (l->section_count < 2) {
        fail("no sections", path);
    }
    const section *last = &l->sections[l->section_count - 1];
    l->word_count = (last->address + last->size_bytes - l->sections[0].address + 3u) / 4u;
    l->shift = allocate(l->word_count, sizeof(*l->shift));
}

static order read_order(const layout *l, const char *path) {
    FILE *file = fopen(path, "r");
    order o = {allocate(l->section_count, sizeof(*o.index)), 0};
    bool *used = allocate(l->section_count, sizeof(*used));
    uint32_t index;

    if (file == NULL) {
        fail("cannot open", path);
    }
    while (fscanf(file, "%u", &index) == 1) {
        if (index == 0 || index >= l->section_count || used[index]) {
            fail("index out of range or repeated", path);
        }
        used[index] = true;
        o.index[o.count++] = index;
    }
    fclose(file);
    free(used);
    if (o.count <= MOVE_MAX) {
        fail("too few sections to order", path);
    }
    return o;
}

static trace read_trace(const char *path) {
    FILE *file = fopen(path, "rb");
    trace t = {NULL, 0};

    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        fail("cannot open", path);
    }
    const long size_bytes = ftell(file);
    if (size_bytes <= 0 || size_bytes % 8 != 0) {
        fail("not a trace", path);
    }
    rewind(file);
    t.count = (size_t)size_bytes / 4u;
    t.words = allocate(t.count, sizeof(*t.words));
    if (fread(t.words, sizeof(*t.words), t.count, file) != t.count) {
        fail("cannot read", path);
    }
    fclose(file);
    return t;
}

/* ----------------------------------------------------------- simulation */

static bool cache_misses(cache *c, uint32_t line) {
    const uint32_t set = line % CACHE_SETS;
    uint32_t *ways = c->line[set];
    uint32_t way;

    for (way = 0; way < CACHE_WAYS; ++way) {
        if (ways[way] == line) {
            return false;
        }
    }
    for (way = 0; way < CACHE_WAYS && ways[way] != NO_LINE; ++way) {
    }
    if (way == CACHE_WAYS && c->random) {
        c->lfsr = (c->lfsr >> 1) ^ ((c->lfsr & 1u) != 0 ? 0xB400u : 0u);
        way = c->lfsr % CACHE_WAYS;
    } else if (way == CACHE_WAYS) {
        way = c->next_way[set]++ % CACHE_WAYS;
    }
    ways[way] = line;
    return true;
}

/* Misses of one picture, from an empty cache, with the current shifts. */
static uint64_t simulate(const layout *l, const trace *t, bool random) {
    const uint32_t base = l->sections[0].address;
    uint32_t last = NO_LINE;
    uint64_t misses = 0;
    cache c;

    memset(&c, 0, sizeof(c));
    memset(c.line, 0xFF, sizeof(c.line));
    c.lfsr = 0xACE1u;
    c.random = random;
    for (size_t i = 0; i < t->count; i += 2) {
        size_t word = (t->words[i] - base) / 4u;
        uint32_t address = t->words[i];
        uint32_t left = t->words[i + 1];

        while (left > 0) {
            /* A run can fall through into the next section. */
            const int32_t shift = word < l->word_count ? l->shift[word] : 0;
            uint32_t n = 1;
            while (n < left && (word + n < l->word_count ? l->shift[word + n] : 0) == shift) {
                ++n;
            }
            const uint32_t begin = address + (uint32_t)shift;
            const uint32_t end_line = (begin + n * 4u - 4u) >> LINE_SHIFT;
            for (uint32_t line = begin >> LINE_SHIFT; line <= end_line; ++line) {
                if (line != last) {
                    last = line;
                    misses += cache_misses(&c, line) ? 1u : 0u;
                }
            }
            address += n * 4u;
            word += n;
            left -= n;
        }
    }
    return misses;
}

/* Place the ordered sections behind section 0. The others are taken to stay
 * put: they are cold, and moving them costs more time than it changes. */
static void place(layout *l, const order *o) {
    const uint32_t base = l->sections[0].address;
    uint32_t at = base + l->sections[0].size_bytes;

    for (size_t k = 0; k < o->count; ++k) {
        const section *s = &l->sections[o->index[k]];
        const size_t first = (s->address - base) / 4u;
        const size_t words = (s->size_bytes + 3u) / 4u;

        at = (at + SECTION_ALIGN - 1u) & ~(SECTION_ALIGN - 1u);
        const int32_t shift = (int32_t)(at - s->address);
        if (l->shift[first] != shift) {
            for (size_t w = first; w < first + words; ++w) {
                l->shift[w] = shift;
            }
        }
        at += s->size_bytes;
    }
}

/* The sum over all traces and policies: divide by both for a mean. */
static uint64_t total_misses(layout *l, const order *o) {
    uint64_t misses = 0;

    place(l, o);
    for (size_t t = 0; t < l->trace_count; ++t) {
        misses += simulate(l, &l->traces[t], true) + simulate(l, &l->traces[t], false);
    }
    return misses;
}

/* ------------------------------------------------------------- commands */

static int compare_pairs(const void *a, const void *b) {
    const uint64_t x = *(const uint64_t *)a;
    const uint64_t y = *(const uint64_t *)b;

    return (x > y) - (x < y);
}

static uint32_t section_at(const layout *l, uint32_t address) {
    size_t low = 0;
    size_t high = l->section_count - 1;

    while (low < high) {
        const size_t middle = (low + high + 1u) / 2u;
        if (l->sections[middle].address <= address) {
            low = middle;
        } else {
            high = middle - 1u;
        }
    }
    return (uint32_t)low;
}

/* "run SECTION INSTRUCTIONS" for each executed section, in order of first
 * use, then "step A B COUNT" for each pair executed one after the other. */
static void print_counts(const layout *l) {
    const uint32_t base = l->sections[0].address;
    uint64_t *executed = allocate(l->section_count, sizeof(*executed));
    uint32_t *first_use = allocate(l->section_count, sizeof(*first_use));
    size_t used = 0;
    size_t pair_count = 0;
    size_t capacity = 0;

    for (size_t t = 0; t < l->trace_count; ++t) {
        capacity += l->traces[t].count / 2u;
    }
    uint64_t *pairs = allocate(capacity, sizeof(*pairs));
    for (size_t t = 0; t < l->trace_count; ++t) {
        uint32_t previous = 0;
        for (size_t i = 0; i < l->traces[t].count; i += 2) {
            const uint32_t address = l->traces[t].words[i];
            if (address < base || (address - base) / 4u >= l->word_count) {
                continue;
            }
            const uint32_t s = section_at(l, address);
            if (executed[s] == 0) {
                first_use[used++] = s;
            }
            executed[s] += l->traces[t].words[i + 1];
            if (previous != 0 && s != 0 && previous != s) {
                const uint64_t low = previous < s ? previous : s;
                const uint64_t high = previous < s ? s : previous;
                pairs[pair_count++] = low << 32 | high;
            }
            previous = s;
        }
    }
    for (size_t i = 0; i < used; ++i) {
        printf("run %u %llu\n", first_use[i], (unsigned long long)executed[first_use[i]]);
    }
    qsort(pairs, pair_count, sizeof(*pairs), compare_pairs);
    for (size_t i = 0; i < pair_count;) {
        size_t next = i;
        while (next < pair_count && pairs[next] == pairs[i]) {
            ++next;
        }
        printf("step %u %u %zu\n", (uint32_t)(pairs[i] >> 32), (uint32_t)pairs[i], next - i);
        i = next;
    }
    free(pairs);
    free(first_use);
    free(executed);
}

/* One line: the misses of each trace. */
static void print_scores(layout *l, const order *o) {
    if (o != NULL) {
        place(l, o);
    }
    for (size_t t = 0; t < l->trace_count; ++t) {
        const uint64_t misses =
            simulate(l, &l->traces[t], true) + simulate(l, &l->traces[t], false);
        printf("%.0f%c", (double)misses / POLICIES, t + 1 < l->trace_count ? ' ' : '\n');
    }
}

static size_t random_below(size_t limit) {
    return (size_t)rand() % limit;
}

/* `out` is `in` with `length` neighbours from `from` moved to start at `to`. */
static void move_group(const order *in, order *out, size_t from, size_t to, size_t length) {
    uint32_t group[MOVE_MAX];

    memcpy(out->index, in->index, in->count * sizeof(*in->index));
    out->count = in->count;
    memcpy(group, in->index + from, length * sizeof(group[0]));
    if (to > from) {
        memmove(out->index + from, out->index + from + length, (to - from) * sizeof(group[0]));
    } else {
        memmove(out->index + to + length, out->index + to, (from - to) * sizeof(group[0]));
    }
    memcpy(out->index + to, group, length * sizeof(group[0]));
}

/* Keep random moves that cost fewer misses until the time is up, then print
 * the order. The number of moves tried depends on the machine, so two runs
 * do not give the same order; its score is what is checked. */
static void search(layout *l, order *best, long seconds, unsigned seed) {
    order trial = {allocate(best->count, sizeof(*trial.index)), best->count};
    const time_t end = time(NULL) + seconds;
    uint64_t best_misses = total_misses(l, best);

    srand(seed);
    while (time(NULL) < end) {
        const size_t length = 1u + random_below(MOVE_MAX);
        const size_t from = random_below(best->count - length);
        const size_t to = random_below(best->count - length);
        if (from == to) {
            continue;
        }
        move_group(best, &trial, from, to, length);
        const uint64_t misses = total_misses(l, &trial);
        if (misses < best_misses) {
            uint32_t *const previous = best->index;
            best->index = trial.index;
            trial.index = previous;
            best_misses = misses;
        }
    }
    for (size_t i = 0; i < best->count; ++i) {
        printf("%u\n", best->index[i]);
    }
    free(trial.index);
}

int main(int argc, char **argv) {
    const char *const command = argc > 2 ? argv[2] : "";
    int first_trace = 0;
    layout l = {0};

    if (strcmp(command, "counts") == 0) {
        first_trace = 3;
    } else if (strcmp(command, "score") == 0) {
        first_trace = 4;
    } else if (strcmp(command, "search") == 0) {
        first_trace = 6;
    }
    if (first_trace == 0 || argc <= first_trace) {
        fail("usage", "SECTIONS counts|score ORDER|search ORDER SECONDS SEED, then TRACE...");
    }
    read_sections(&l, argv[1]);
    l.trace_count = (size_t)(argc - first_trace);
    l.traces = allocate(l.trace_count, sizeof(*l.traces));
    for (size_t t = 0; t < l.trace_count; ++t) {
        l.traces[t] = read_trace(argv[(size_t)first_trace + t]);
    }
    if (first_trace == 3) {
        print_counts(&l);
    } else if (first_trace == 4 && strcmp(argv[3], "-") == 0) {
        print_scores(&l, NULL);
    } else {
        order o = read_order(&l, argv[3]);
        if (first_trace == 4) {
            print_scores(&l, &o);
        } else {
            search(&l, &o, strtol(argv[4], NULL, 10), (unsigned)strtoul(argv[5], NULL, 10));
        }
        free(o.index);
    }
    for (size_t t = 0; t < l.trace_count; ++t) {
        free(l.traces[t].words);
    }
    free(l.traces);
    free(l.shift);
    free(l.sections);
    return EXIT_SUCCESS;
}
