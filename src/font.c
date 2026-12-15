#include "font.h"

#define CH_DROP 0 // e.g. '\r' of CRLF line ends
#define CH_ELLIPSIS 1
static __code const char *__code const expansions[] = {"", "..."};

uint8_t charset_from_unicode(uint16_t cp)
{
    uint8_t i;
    if (cp == '\t')
        return ' ';
    if (cp == '\r')
        return CH_DROP;
    if (cp == '\n' || (cp >= 0x20 && cp < 0x7F))
        return (uint8_t)cp;
    for (i = 0; i < font_extra_count; i++)
        if (font_unicode[i] == cp)
          return FONT_EXTRA_FIRST + i;
    switch (cp) 
    {
    case 0x00A0: return ' ';               // no-break space
    case 0x2018: case 0x2019: return '\''; // curly single quotes
    case 0x201C: case 0x201D: case 0x201E: return '"'; // curly double quotes
    case 0x2010: case 0x2011: return '-';  // hyphen, non-breaking hyphen
    case 0x2022: return '*';               // bullet
    case 0x2026: return CH_ELLIPSIS;
    default: return FONT_REPLACEMENT;
    }
}

__code const char *charset_expansion(uint8_t code)
{
    return code < sizeof(expansions) / sizeof(expansions[0]) ? expansions[code] : "";
}
