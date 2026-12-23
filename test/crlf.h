#pragma once

// \r\n => \n, in place: what programs print on Windows
static void crlf_to_lf(char* text) {
  char* end = text;
  for (char* c = text; *c; c++) {
    if (c[0] != '\r' || c[1] != '\n') {
      *end++ = *c;
    }
  }
  *end = '\0';
}
