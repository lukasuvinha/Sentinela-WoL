#pragma once

// ---------------------------------------------------------------
// De onde vem a configuracao, e quando ela e gravada
// ---------------------------------------------------------------
// REGRA QUE MANDA NAS OUTRAS: nada aqui para nem reinicia a placa. Se a
// memoria falhar de qualquer jeito, a vigia segue com o que veio compilado do
// secrets.h, e o aviso diz o que houve.
//
// Sao duas copias iguais. Ao gravar, uma por vez, conferindo lendo de volta:
// se a luz acabar no meio, a outra esta inteira.
//
// O secrets.h continua valendo: se ele mudar e o firmware for regravado, a
// placa importa de novo. Sem isso, corrigir a senha do Wi-Fi ali nao teria
// efeito nenhum. A comparacao e com o secrets.h importado por ultimo, e nao
// com a configuracao em uso - senao o mesmo firmware desfaria a cada boot o
// que for editado na placa.
//
// A memoria entra por parametro, e e isso que deixa testar no PC a falta de
// luz em cada byte. A de verdade esta em configuracao_nvs.h.

#include <stdio.h>

#include "configuracao.h"

struct MemoriaConfig {
  virtual bool abrir() = 0;
  virtual void fechar() = 0;
  // Devolve o tamanho guardado: 0 = nada, negativo = falha ao ler. Se nao
  // couber em "cabe", devolve o tamanho mesmo assim e nao copia.
  virtual int  ler(int copia, uint8_t* destino, int cabe) = 0;
  virtual bool gravar(int copia, const uint8_t* origem, int n) = 0;
};

enum OrigemConfig { ORIGEM_PLACA, ORIGEM_PRIMEIRA_VEZ, ORIGEM_REIMPORTADA, ORIGEM_COMPILADA };

// Somaveis: pode acontecer mais de um no mesmo boot.
enum AvisoConfig {
  AVISO_COPIA_ESTRAGADA = 1,
  AVISO_TUDO_ESTRAGADO  = 2,
  AVISO_SEM_MEMORIA     = 4,
  AVISO_NAO_GRAVOU      = 8,
  AVISO_MAIS_NOVA       = 16,
  AVISO_SECRETS_RUIM    = 32
};

struct Carga {
  Config       config;
  OrigemConfig origem;
  int          avisos;
  ErroConfig   erro;     // o que o secrets.h tem de errado
};

inline const char* textoOrigem(OrigemConfig o) {
  switch (o) {
    case ORIGEM_PLACA:        return "lida da placa";
    // "Ou apagada": o core apaga a area sozinho se ela ficar ilegivel, antes
    // do setup(). Daqui nao da para distinguir de uma placa nova.
    case ORIGEM_PRIMEIRA_VEZ: return "importada do secrets.h (memoria vazia ou apagada)";
    case ORIGEM_REIMPORTADA:  return "importada de novo, porque o secrets.h mudou";
    case ORIGEM_COMPILADA:    return "a do secrets.h, sem usar a salva";
  }
  return "desconhecida";
}

// Ate 55 caracteres, que e o que cabe no historico. Nunca inclui valor de
// campo nenhum: a senha esta entre eles.
inline void textoAviso(char* saida, size_t tamanho, const Carga& r, int aviso) {
  const char* t = "";
  switch (aviso) {
    case AVISO_COPIA_ESTRAGADA: t = "ERRO: copia da configuracao estragada, usei a outra";  break;
    case AVISO_TUDO_ESTRAGADO:  t = "ERRO: configuracao estragada, usei a do secrets.h";    break;
    case AVISO_SEM_MEMORIA:     t = "ERRO: memoria da configuracao nao abriu";              break;
    case AVISO_NAO_GRAVOU:      t = "ERRO: a configuracao nao foi gravada na placa";        break;
    case AVISO_MAIS_NOVA:       t = "ERRO: configuracao de firmware mais novo, nao mexi";   break;
    case AVISO_SECRETS_RUIM:
      snprintf(saida, tamanho, "ERRO: secrets.h recusado (%s)", textoErro(r.erro));
      return;
  }
  snprintf(saida, tamanho, "%s", t);
}

// Resume o conteudo da configuracao num numero, para saber se o secrets.h
// mudou. A ordem e a impressao entram zeradas, senao ela dependeria de si.
inline uint32_t impressaoDaConfig(const Config& c, int versao = CONFIG_VERSAO) {
  uint8_t b[CONFIG_BYTES_MAX];
  const int n = montarConfig(b, sizeof(b), c, 0, 0, versao);
  return n > 0 ? ler32(b + n - 4) : 0;
}

// O secrets.h de agora e o mesmo que foi importado? A fase 1 fez a impressao
// sem o intervalo, entao com ela a comparacao e na versao 1 - e so vale se
// ninguem escreveu um intervalo no secrets.h desde entao.
inline bool mesmoSecrets(const Config& compilada, uint32_t impressao, int versao) {
  if (versao < 2) {
    for (int i = 0; i < compilada.total; i++) {
      if (compilada.maquinas[i].intervaloSegundos != INTERVALO_PADRAO_S) return false;
    }
  }
  return impressaoDaConfig(compilada, versao) == impressao;
}

// Maior que o formato de hoje, para reconhecer um mais novo.
const int LEITURA_MAX = 768;

inline bool gravarConferindo(MemoriaConfig& mem, int copia, const uint8_t* b, int n) {
  if (!mem.gravar(copia, b, n)) return false;
  uint8_t lido[LEITURA_MAX];
  return mem.ler(copia, lido, sizeof(lido)) == n && memcmp(lido, b, n) == 0;
}

// limite: quantas maquinas ESTE firmware sabe vigiar.
inline void carregarConfig(MemoriaConfig& mem, const Config& compilada, Carga& r,
                           int limite = MAQUINAS_MAX) {
  r.config = compilada;
  r.origem = ORIGEM_COMPILADA;
  r.avisos = 0;
  r.erro   = validarConfig(compilada);
  if (r.erro != CFG_OK) r.avisos |= AVISO_SECRETS_RUIM;

  if (!mem.abrir()) {
    r.avisos |= AVISO_SEM_MEMORIA;
    return;
  }

  // 1. Le as duas copias e fica com a mais recente entre as boas.
  int      boa = -1, versaoBoa = CONFIG_VERSAO;
  uint32_t ordemBoa = 0, impressaoBoa = 0;
  uint32_t soma[2] = {0, 0};
  int      tamanho[2] = {0, 0};
  int      estragadas = 0;
  bool     maisNova = false;
  for (int i = 0; i < 2; i++) {
    uint8_t   b[LEITURA_MAX];
    const int n = mem.ler(i, b, sizeof(b));
    if (n > (int)sizeof(b)) { maisNova = true; continue; }
    Config        lida;
    uint32_t      ordem = 0, impressao = 0;
    switch (desmontarConfig(b, n, lida, ordem, impressao)) {
      case CONFIG_VAZIA:     break;
      case CONFIG_ESTRAGADA: estragadas++; break;
      case CONFIG_MAIS_NOVA: maisNova = true; break;
      case CONFIG_BOA:
        // Valida, mas de um firmware que vigia mais maquinas que este. Mesmo
        // tratamento de um formato mais novo: nao usa e nao apaga.
        if (lida.total > limite) { maisNova = true; break; }
        tamanho[i] = n;
        soma[i]    = ler32(b + n - 4);
        // Pela diferenca, e nao por ">": assim continua certo quando a ordem
        // da a volta e recomeca do zero.
        if (boa < 0 || (int32_t)(ordem - ordemBoa) > 0) {
          boa          = i;
          versaoBoa    = b[4];
          ordemBoa     = ordem;
          impressaoBoa = impressao;
          r.config     = lida;
        }
        break;
    }
  }

  // 2. Decide qual vale.
  const bool     secretsBom = r.erro == CFG_OK;
  const uint32_t impressao  = impressaoDaConfig(compilada);
  uint32_t       ordem      = ordemBoa;
  if (boa >= 0 && (!secretsBom || mesmoSecrets(compilada, impressaoBoa, versaoBoa))) {
    r.origem = ORIGEM_PLACA;
    // Convertida: passa a valer a impressao do formato novo.
    if (secretsBom) impressaoBoa = impressao;
    if (estragadas > 0) r.avisos |= AVISO_COPIA_ESTRAGADA;
  } else {
    r.config     = compilada;
    impressaoBoa = impressao;
    ordem        = ordemBoa + 1;
    if (boa >= 0) {
      r.origem = ORIGEM_REIMPORTADA;
    } else if (estragadas > 0) {
      r.avisos |= AVISO_TUDO_ESTRAGADO;
    } else if (!maisNova && secretsBom) {
      r.origem = ORIGEM_PRIMEIRA_VEZ;
    }
  }

  // 3. Deixa as duas copias iguais ao que esta em uso. Num boot normal elas
  // ja estao, e nada e gravado.
  if (maisNova) {
    // Um firmware antigo voltou por cima de um novo. Sobrescrever apagaria o
    // que so o novo entende.
    r.avisos |= AVISO_MAIS_NOVA;
    if (r.origem == ORIGEM_REIMPORTADA) r.origem = ORIGEM_COMPILADA;
  } else if (secretsBom || (r.origem == ORIGEM_PLACA && versaoBoa == CONFIG_VERSAO)) {
    // Versao antiga com secrets.h ruim fica como esta: sem ele nao da para
    // refazer a impressao, e o proximo boot importaria por cima.
    uint8_t   b[CONFIG_BYTES_MAX];
    const int n = montarConfig(b, sizeof(b), r.config, ordem, impressaoBoa);
    // Primeiro a copia que NAO e a boa: a boa so e tocada depois que a outra
    // foi gravada e conferida.
    const int primeira = boa == 0 ? 1 : 0;
    for (int k = 0; k < 2; k++) {
      const int i = k == 0 ? primeira : 1 - primeira;
      if (tamanho[i] == n && soma[i] == ler32(b + n - 4)) continue;
      if (!gravarConferindo(mem, i, b, n)) {
        r.avisos |= AVISO_NAO_GRAVOU;
        if (boa >= 0) break;
      }
    }
  }
  mem.fechar();
}
