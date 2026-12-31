#pragma once

// Troca os sinais que o navegador leria como codigo da pagina.
//
// Os nomes das maquinas passaram a vir da flash, e mais adiante virao do
// navegador. Sem isto, um nome como "<script>..." deixaria de ser texto e
// viraria programa rodando na tela de quem abre a pagina.
//
// Sem Arduino.h, para poder ser testado no PC.

#include <stddef.h>
#include <string.h>

// Nunca corta no meio de um sinal trocado: o que nao cabe inteiro fica fora.
inline void escaparHtml(char* saida, size_t tamanho, const char* texto) {
  if (tamanho == 0) return;
  size_t n = 0;
  for (; *texto != '\0'; texto++) {
    const char  comum[2] = {*texto, '\0'};
    const char* troca    = comum;
    switch (*texto) {
      case '<':  troca = "&lt;";   break;
      case '>':  troca = "&gt;";   break;
      case '&':  troca = "&amp;";  break;
      case '"':  troca = "&quot;"; break;
      case '\'': troca = "&#39;";  break;
    }
    const size_t t = strlen(troca);
    if (n + t >= tamanho) break;
    memcpy(saida + n, troca, t);
    n += t;
  }
  saida[n] = '\0';
}
