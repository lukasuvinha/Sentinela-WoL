#pragma once

// ---------------------------------------------------------------
// Quem checar, quem acordar, e quando
// ---------------------------------------------------------------
// So decide. Quem manda o ping e o pacote e o main.cpp, que conta aqui o que
// aconteceu. O relogio entra por parametro, como em historico.h, e e isso que
// deixa simular no PC horas de vigia com 100 maquinas em segundos.
//
// TODA COMPARACAO DE TEMPO E POR SUBTRACAO, em uint32_t. Guardar "quando foi"
// e perguntar "quanto passou" continua certo quando o millis() da a volta, aos
// ~49,7 dias. Guardar "quando sera a proxima" quebraria ali: a condicao
// ficaria falsa por ~49 dias, sem uma mensagem sequer.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "configuracao.h"

const uint32_t ESPACO_ENTRE_WOL_MS      = 12UL * 1000UL;         // maquinas diferentes
const uint32_t INTERVALO_RETENTATIVA_MS = 5UL * 60UL * 1000UL;
const uint32_t REPETIR_FALHA_LOCAL_MS   = 10UL * 1000UL;
const uint32_t PAUSA_MS                 = 12UL * 3600UL * 1000UL;

// Tentativas no ritmo do tempo de boot antes de espacar. Evita martelar a
// rede com a maquina fora da tomada, sem nunca desistir.
const int TENTATIVAS_RAPIDAS = 3;
const int FALHAS_LOCAIS_MAX  = 3;

enum EstadoAlvo { DESCONHECIDO, ONLINE, OFFLINE };

struct Vigilancia {
  EstadoAlvo estado;
  uint32_t   estadoDesde;         // ultima mudanca de estado, para a pagina
  uint32_t   ultimaVerificacao;   // quando TERMINOU
  uint32_t   intervalo;           // quanto esperar depois dela
  int        tentativasWol;       // desde a ultima vez que subiu
  int        subiuApos;           // tentativas que a ultima subida levou
  int        wolTotal;            // desde o boot do ESP32
  bool       querAcordar;         // na fila do pacote
  uint32_t   querDesde;
  bool       pausada;
  uint32_t   pausadaEm;
  uint32_t   pausaMs;             // quanto dura, a partir de pausadaEm
};

struct Vigia {
  Vigilancia* m;
  int         total;
  bool        jaAcordou;
  uint32_t    ultimoWol;
  int         ultimaAcordada;
  int         falhasLocais;       // seguidas, da placa e nao de uma maquina
  uint32_t    falhaEm;            // a ultima delas
};

enum Acao { NADA, PINGAR, ACORDAR, PAUSA_ACABOU };
struct Passo { Acao acao; int maquina; };

enum ResultadoPing { PING_RESPONDEU, PING_SEM_RESPOSTA, PING_FALHA_LOCAL };
enum Evento { JA_ESTAVA_NO_AR, CONTINUA_NO_AR, SUBIU, CAIU, CONTINUA_FORA, FALHA_LOCAL, HORA_DE_REINICIAR };

inline void agendar(Vigilancia& x, uint32_t agora, uint32_t espera) {
  x.ultimaVerificacao = agora;
  x.intervalo         = espera;
}

inline void iniciarVigia(Vigia& v, Vigilancia* m, int total, uint32_t agora) {
  memset(&v, 0, sizeof(v));
  memset(m, 0, sizeof(*m) * total);
  v.m     = m;
  v.total = total;
  for (int i = 0; i < total; i++) m[i].estadoDesde = m[i].ultimaVerificacao = agora;
}

inline void pausar(Vigia& v, int i, uint32_t agora, uint32_t ms = PAUSA_MS) {
  Vigilancia& x = v.m[i];
  x.pausada     = true;
  x.pausadaEm   = agora;
  x.pausaMs     = ms;
  x.querAcordar = false;
}

// Volta checando na hora. Se estiver desligada, as tentativas rapidas
// recomecam: ela pode ter acabado de ser religada na tomada.
inline void retomar(Vigia& v, int i, uint32_t agora) {
  Vigilancia& x = v.m[i];
  x.pausada       = false;
  x.tentativasWol = 0;
  agendar(x, agora, 0);
}

// Uma coisa por vez: o ping bloqueia, e entre uma maquina e outra a pagina
// precisa ser atendida.
inline Passo proximoPasso(Vigia& v, uint32_t agora) {
  Passo p = {NADA, 0};

  for (int i = 0; i < v.total; i++) {
    if (v.m[i].pausada && agora - v.m[i].pausadaEm >= v.m[i].pausaMs) {
      retomar(v, i, agora);
      p.acao = PAUSA_ACABOU;
      p.maquina = i;
      return p;
    }
  }

  // Acordar vem antes de checar: quem esta fora e o motivo de o aparelho
  // existir. O espaco evita que todas liguem juntas depois de uma queda de
  // energia, o pior momento para a tomada e o nobreak. Vale so entre maquinas
  // diferentes; repetir a mesma ja tem o tempo de boot no meio.
  uint32_t maior = 0;
  for (int i = 0; i < v.total; i++) {
    if (!v.m[i].querAcordar) continue;
    const uint32_t espera = agora - v.m[i].querDesde;
    if (p.acao == NADA || espera > maior) { p.acao = ACORDAR; p.maquina = i; maior = espera; }
  }
  if (p.acao == ACORDAR) {
    // O espaco e conferido depois de escolher, senao a ultima acordada, que
    // nao precisa esperar por si mesma, passaria na frente da fila.
    if (!v.jaAcordou || v.ultimaAcordada == p.maquina || agora - v.ultimoWol >= ESPACO_ENTRE_WOL_MS) return p;
    p.acao = NADA;
  }

  // O defeito e da placa: checar a proxima maquina agora falharia igual, e as
  // tres falhas que reiniciam se gastariam em menos de um segundo.
  if (v.falhasLocais > 0 && agora - v.falhaEm < REPETIR_FALHA_LOCAL_MS) return p;

  // A MAIS ATRASADA, e nao a primeira da lista. Atendendo a primeira, em
  // sobrecarga as ultimas nunca eram checadas, sem aviso nenhum.
  for (int i = 0; i < v.total; i++) {
    const Vigilancia& x = v.m[i];
    if (x.pausada || x.querAcordar) continue;
    const uint32_t passou = agora - x.ultimaVerificacao;
    if (passou < x.intervalo) continue;
    const uint32_t atraso = passou - x.intervalo;
    if (p.acao == NADA || atraso > maior) { p.acao = PINGAR; p.maquina = i; maior = atraso; }
  }
  return p;
}

inline Evento aoPingar(Vigia& v, int i, const Maquina& maquina, ResultadoPing r, uint32_t agora) {
  Vigilancia& x = v.m[i];

  // Defeito da placa nao diz nada sobre a maquina: nem estado, nem pacote.
  // Uma falha isolada se resolve sozinha; tres seguidas, so reiniciando.
  if (r == PING_FALHA_LOCAL) {
    agendar(x, agora, REPETIR_FALHA_LOCAL_MS);
    v.falhaEm = agora;
    return ++v.falhasLocais >= FALHAS_LOCAIS_MAX ? HORA_DE_REINICIAR : FALHA_LOCAL;
  }
  v.falhasLocais = 0;

  const EstadoAlvo antes = x.estado;
  if (r == PING_RESPONDEU) {
    agendar(x, agora, maquina.intervaloSegundos * 1000UL);
    x.estado = ONLINE;
    if (antes == ONLINE) return CONTINUA_NO_AR;
    x.estadoDesde   = agora;
    x.subiuApos     = x.tentativasWol;
    x.tentativasWol = 0;
    return antes == OFFLINE ? SUBIU : JA_ESTAVA_NO_AR;
  }

  x.estado      = OFFLINE;
  // O ping atende a pagina enquanto espera, e a pausa pode ter chegado ai.
  x.querAcordar = !x.pausada;
  x.querDesde   = agora;
  if (antes == OFFLINE) return CONTINUA_FORA;
  x.estadoDesde = agora;
  return CAIU;
}

// Chamar depois de mandar o pacote. Devolve o numero da tentativa.
inline int aoAcordar(Vigia& v, int i, const Maquina& maquina, uint32_t agora) {
  Vigilancia& x = v.m[i];
  x.querAcordar = false;
  x.tentativasWol++;
  x.wolTotal++;
  v.jaAcordou      = true;
  v.ultimoWol      = agora;
  v.ultimaAcordada = i;
  // Aqui NAO entra o intervalo da maquina: um intervalo de 10 s viraria
  // ping sem parar em maquina desligada, que ja encheu esta rede uma vez.
  agendar(x, agora, x.tentativasWol <= TENTATIVAS_RAPIDAS ? maquina.bootSegundos * 1000UL
                                                          : INTERVALO_RETENTATIVA_MS);
  return x.tentativasWol;
}

// ---- Pausas que atravessam o reinicio ------------------------------------
// Fica na RTC RAM, que o reinicio nao apaga e que nao gasta flash. Falta de
// luz apaga, e a maquina volta a ser vigiada: e o lado seguro do erro.
//
// Guarda quanto FALTA, porque o relogio recomeca do zero no boot, e o MAC,
// porque a posicao na lista pode mudar entre um firmware e outro.
struct PausasGuardadas {
  uint32_t magia;
  uint32_t restanteMs[MAQUINAS_MAX];
  uint8_t  mac[MAQUINAS_MAX][6];
  uint32_t soma;
};
const uint32_t PAUSAS_MAGIA = 0x50415553;

inline uint32_t somaDasPausas(const PausasGuardadas& g) {
  return crc32((const uint8_t*)&g, offsetof(PausasGuardadas, soma));
}

inline void guardarPausas(PausasGuardadas& g, const Vigia& v, const Maquina* maquinas, uint32_t agora) {
  memset(&g, 0, sizeof(g));
  g.magia = PAUSAS_MAGIA;
  for (int i = 0; i < v.total && i < MAQUINAS_MAX; i++) {
    const Vigilancia& x = v.m[i];
    const uint32_t passou = agora - x.pausadaEm;
    if (!x.pausada || passou >= x.pausaMs) continue;
    g.restanteMs[i] = x.pausaMs - passou;
    memcpy(g.mac[i], maquinas[i].mac, 6);
  }
  g.soma = somaDasPausas(g);
}

// Devolve quantas voltaram. Depois de faltar luz a memoria vem com lixo, e a
// soma nao confere.
inline int restaurarPausas(const PausasGuardadas& g, Vigia& v, const Maquina* maquinas, uint32_t agora) {
  if (g.magia != PAUSAS_MAGIA || g.soma != somaDasPausas(g)) return 0;
  int voltaram = 0;
  for (int k = 0; k < MAQUINAS_MAX; k++) {
    if (g.restanteMs[k] == 0 || g.restanteMs[k] > PAUSA_MS) continue;
    for (int i = 0; i < v.total; i++) {
      if (memcmp(maquinas[i].mac, g.mac[k], 6) != 0) continue;
      pausar(v, i, agora, g.restanteMs[k]);
      voltaram++;
    }
  }
  return voltaram;
}
