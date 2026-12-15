#include "text.h"

#include <string.h>

typedef struct { uint32_t first, last; int32_t delta; } UnicodeRange;
#include "unicode_ranges.inc"

static const UnicodeRange *find_range(const UnicodeRange *ranges, size_t size, uint32_t code)
{
    size_t first = 0, end = size;
    while (first < end) {
        size_t middle = first + (end - first) / 2;
        const UnicodeRange *range = &ranges[middle];
        if (code < range->first) {
            end = middle;
        } else if (code > range->last) {
            first = middle + 1;
        } else {
            return range;
        }
    }
    return NULL;
}

FenixBytes fenix_text(const char *text)
{
    return (FenixBytes){(const uint8_t *)text, strlen(text)};
}

bool fenix_text_equal(FenixBytes a, FenixBytes b)
{
    return a.size == b.size && (!a.size || !memcmp(a.data, b.data, a.size));
}

bool fenix_text_space(uint32_t c)
{
    return c == 0x20 || (c >= 9 && c <= 13) || c == 0x85 || c == 0xa0 || c == 0x1680 ||
        (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f ||
        c == 0x205f || c == 0x3000;
}

bool fenix_text_alphabetic(uint32_t character)
{
    if (character <= 0x7f) {
        unsigned c = character | 0x20;
        return c >= 'a' && c <= 'z';
    }
    return find_range(alphabetic_ranges, sizeof(alphabetic_ranges) / sizeof(*alphabetic_ranges),
                      character) != NULL;
}

uint32_t fenix_text_fold(uint32_t character)
{
    if (character <= 0x7f) {
        return character >= 'A' && character <= 'Z' ? character | 0x20 : character;
    }
    const UnicodeRange *range = find_range(lowercase_ranges,
        sizeof(lowercase_ranges) / sizeof(*lowercase_ranges), character);
    return range ? (uint32_t)((int32_t)character + range->delta) : character;
}

FenixBytes fenix_text_trim(FenixBytes text)
{
    const uint8_t *start = NULL;
    const uint8_t *end = NULL;
    while (text.size) {
        const uint8_t *cursor = text.data;
        if (!fenix_text_space(fenix_utf8_next(&text))) {
            if (!start) { start = cursor; }
            end = text.data;
        }
    }
    return start ? (FenixBytes){start, (size_t)(end - start)} : (FenixBytes){0};
}

FenixBytes fenix_text_before(FenixBytes text, FenixBytes separator)
{
    if (!separator.size || separator.size > text.size) { return text; }
    for (size_t i = 0; i <= text.size - separator.size; ++i) {
        if (text.data[i] == separator.data[0] && !memcmp(text.data + i, separator.data, separator.size)) {
            text.size = i;
            break;
        }
    }
    return text;
}

bool fenix_text_contains(FenixBytes text, FenixBytes term)
{
    return !term.size || fenix_text_before(text, term).size < text.size;
}

bool fenix_text_equal_folded(FenixBytes a, FenixBytes b)
{
    while (a.size && b.size) {
        if (fenix_text_fold(fenix_utf8_next(&a)) != fenix_text_fold(fenix_utf8_next(&b))) { return false; }
    }
    return !a.size && !b.size;
}

bool fenix_text_contains_folded(FenixBytes text, FenixBytes term)
{
    for (; text.size; fenix_utf8_next(&text)) {
        FenixBytes candidate = text, target = term;
        while (target.size && candidate.size) {
            uint32_t a = fenix_text_fold(fenix_utf8_next(&candidate));
            uint32_t b = fenix_text_fold(fenix_utf8_next(&target));
            if (a != b) { break; }
            if (!target.size) { return true; }
        }
        if (!term.size) { return true; }
    }
    return false;
}
