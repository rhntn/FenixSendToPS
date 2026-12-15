#ifndef FENIX_TEXT_H
#define FENIX_TEXT_H

#include "bytes.h"

FenixBytes fenix_text(const char *text);
bool fenix_text_equal(FenixBytes a, FenixBytes b);
bool fenix_text_contains(FenixBytes text, FenixBytes term);
bool fenix_text_contains_folded(FenixBytes text, FenixBytes term);
bool fenix_text_equal_folded(FenixBytes a, FenixBytes b);
bool fenix_text_space(uint32_t character);
bool fenix_text_alphabetic(uint32_t character);
uint32_t fenix_text_fold(uint32_t character);
FenixBytes fenix_text_trim(FenixBytes text);
FenixBytes fenix_text_before(FenixBytes text, FenixBytes separator);

#endif
