#pragma once

// A memoria de verdade da configuracao: a area nvs da flash.
//
// Fina de proposito. Tudo que decide alguma coisa esta em
// configuracao_guarda.h, que roda no PC; aqui so existe a traducao.

#include <Preferences.h>

#include "configuracao_guarda.h"

struct MemoriaNvs : MemoriaConfig {
  Preferences nvs;

  static const char* chave(int copia) { return copia == 0 ? "copia0" : "copia1"; }

  bool abrir() override { return nvs.begin("sentinela", false); }
  void fechar() override { nvs.end(); }

  int ler(int copia, uint8_t* destino, int cabe) override {
    if (!nvs.isKey(chave(copia))) return 0;
    const int n = (int)nvs.getBytesLength(chave(copia));
    if (n == 0) return -1;         // a chave existe e nao da para ler
    if (n > cabe) return n;
    return (int)nvs.getBytes(chave(copia), destino, cabe) == n ? n : -1;
  }

  bool gravar(int copia, const uint8_t* origem, int n) override {
    return (int)nvs.putBytes(chave(copia), origem, n) == n;
  }
};
