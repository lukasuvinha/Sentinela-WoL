#pragma once

// ---------------------------------------------------------------
// Historico de ocorrencias
// ---------------------------------------------------------------
// Este arquivo NAO inclui Arduino.h nem chama millis(): o relogio entra
// sempre por parametro. E isso que permite testar a logica no PC, em
// segundos e sem placa - inclusive a volta a zero do millis(), que na
// placa levaria ~49,7 dias para acontecer. Quem mexer aqui, mantenha assim.
// Para rodar os testes: pio test -e native
//
// Os instantes sao uint32_t, e nao unsigned long. No ESP32 da no mesmo;
// no PC unsigned long tem 64 bits, e a subtracao nao daria a volta: o
// teste do estouro testaria outra conta.

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// Vetor circular de tamanho FIXO, reservado uma vez e imutavel dali em
// diante. Sem String, sem new, sem malloc, sem std::vector.
//
// A razao e direta: este aparelho fica meses ligado registrando eventos.
// Texto de tamanho dinamico neste caminho significaria alocar e liberar
// blocos de tamanhos variados milhares de vezes, que e a receita de
// fragmentacao de heap - exatamente o problema de memoria que o projeto
// passou uma revisao inteira descartando. Nao faz sentido reintroduzi-lo
// pela porta dos fundos so para ter um log bonito.
//
// Entram aqui apenas OCORRENCIAS, nunca o tique de rotina. Com o
// "continua online" de cada ciclo, as 20 posicoes se esgotariam em 100
// minutos e o historico nao serviria para nada.
//
// Sao 20 para uma maquina e mais 4 por maquina extra; com 12, 64. O espaco e
// reservado inteiro desde o inicio, e a pagina mostra so a parte que cabe ao
// numero de maquinas: uma lista de 64 linhas para uma maquina so atrapalha.
const int HISTORICO_TAMANHO = 64;
const int HISTORICO_TEXTO   = 56;

// Quantos instantes de queda cada linha de Wi-Fi guarda. Passando disso o
// mais antigo sai da lista, mas continua no contador.
const int QUEDAS_GUARDADAS = 20;

// Buffer de formatarQuedas(). Pior caso: "ultimas 20: " (12) mais 20
// duracoes. O maior uint32_t de ms e "49d 17h 2min", e as maiores tem 13
// caracteres ("49d 16h 59min"); com "ha " na frente e ", " no meio, 18
// por item: 12 + 20 * 18 = 372. O teste do pior caso confere que cabe.
const int QUEDAS_TEXTO = 400;

struct Ocorrencia {
  uint32_t quando;   // numa linha de quedas, o instante da ULTIMA queda
  char     texto[HISTORICO_TEXTO];

  // So para linha de quedas de Wi-Fi. quedas == 0 quer dizer ocorrencia
  // comum, e os campos abaixo nao valem nada.
  //
  // Os instantes moram em cada posicao, e nao num vetor unico, porque pode
  // haver mais de uma sequencia no historico ao mesmo tempo - basta uma
  // ocorrencia de maquina entre elas. Custa ~5,9 KB de RAM fixa.
  uint32_t quedas;
  uint32_t piorVoltaSeg;
  bool     semRede;                          // caiu e ainda nao voltou
  uint32_t quedaEm[QUEDAS_GUARDADAS];        // circular: queda n em n % tamanho
};

struct Historico {
  Ocorrencia itens[HISTORICO_TAMANHO];
  int proximo;   // onde a proxima entrada sera escrita
  int total;     // quantas ja foram gravadas (satura em HISTORICO_TAMANHO)
};

// i = 0 e a ocorrencia mais recente. Quem chama garante i < h.total.
inline Ocorrencia& ocorrencia(Historico& h, int i) {
  return h.itens[(h.proximo - 1 - i + HISTORICO_TAMANHO * 2) % HISTORICO_TAMANHO];
}

inline int ocorrenciasVisiveis(const Historico& h, int maquinas) {
  int n = 20 + (maquinas > 1 ? (maquinas - 1) * 4 : 0);
  if (n > HISTORICO_TAMANHO) n = HISTORICO_TAMANHO;
  return h.total < n ? h.total : n;
}

// Reserva a proxima posicao, por cima da mais antiga quando esta cheio.
inline Ocorrencia& novaOcorrencia(Historico& h, uint32_t agora) {
  Ocorrencia& o = h.itens[h.proximo];
  o.quando       = agora;
  o.texto[0]     = '\0';
  // Zerar nao e enfeite: a posicao pode ter sido uma linha de quedas, e o
  // contador velho faria uma ocorrencia comum passar por uma.
  o.quedas       = 0;
  o.piorVoltaSeg = 0;
  o.semRede      = false;
  h.proximo = (h.proximo + 1) % HISTORICO_TAMANHO;
  if (h.total < HISTORICO_TAMANHO) h.total++;
  return o;
}

// O vsnprintf trunca no limite do buffer em vez de estourar.
inline void registrarEm(Historico& h, uint32_t agora, const char* formato,
                        va_list args) {
  vsnprintf(novaOcorrencia(h, agora).texto, HISTORICO_TEXTO, formato, args);
}

// ---- Quedas seguidas de Wi-Fi numa linha so -------------------------
// O laco olha o Wi-Fi a cada 50 ms, entao toda oscilacao e percebida. Com
// duas linhas por queda (caiu, voltou), dez oscilacoes enchiam as 20
// posicoes e apagavam o que alguem vai querer ler: quando a maquina caiu
// e quando subiu.
//
// "Seguidas" quer dizer SEM OUTRA OCORRENCIA NO MEIO, e nao "dentro de N
// minutos". Assim a lista continua em ordem: se a maquina parou de
// responder entre duas quedas, a pagina mostra queda, maquina, queda.
inline void escreverTextoQuedas(Ocorrencia& o) {
  const unsigned long n    = (unsigned long)o.quedas;
  const unsigned long pior = (unsigned long)o.piorVoltaSeg;
  if (o.semRede) {
    if (n == 1) snprintf(o.texto, HISTORICO_TEXTO, "Wi-Fi caiu - reconectando");
    else        snprintf(o.texto, HISTORICO_TEXTO, "Wi-Fi caiu %lu vezes - reconectando", n);
  } else {
    if (n == 1) snprintf(o.texto, HISTORICO_TEXTO, "Wi-Fi caiu - voltou apos %lu s", pior);
    else        snprintf(o.texto, HISTORICO_TEXTO, "Wi-Fi caiu %lu vezes - pior volta %lu s", n, pior);
  }
}

inline void registrarQuedaWifi(Historico& h, uint32_t agora) {
  const bool continua = h.total > 0 && ocorrencia(h, 0).quedas > 0;
  Ocorrencia& o = continua ? ocorrencia(h, 0) : novaOcorrencia(h, agora);
  o.quedaEm[o.quedas % QUEDAS_GUARDADAS] = agora;
  o.quedas++;
  o.quando  = agora;
  o.semRede = true;
  escreverTextoQuedas(o);
}

// A demora da volta fica registrada de proposito, e guarda-se a PIOR: e o
// sinal de que o roteador demorou a aceitar o aparelho.
inline void registrarVoltaWifi(Historico& h, uint32_t agora, uint32_t levouSeg) {
  if (h.total == 0 || !ocorrencia(h, 0).semRede) {
    // Hoje nao acontece: a reconexao bloqueia, e nada e registrado entre a
    // queda e a volta. Se um dia acontecer, a volta ganha linha propria em
    // vez de sumir.
    snprintf(novaOcorrencia(h, agora).texto, HISTORICO_TEXTO,
             "Wi-Fi reconectado apos %lu s", (unsigned long)levouSeg);
    return;
  }
  Ocorrencia& o = ocorrencia(h, 0);
  o.semRede = false;
  if (levouSeg > o.piorVoltaSeg) o.piorVoltaSeg = levouSeg;
  escreverTextoQuedas(o);
}

// Escreve "3d 4h 12min" em buf. Omite as unidades maiores quando zero.
inline void formatarDuracao(char* buf, size_t tam, uint32_t ms) {
  const unsigned long s = ms / 1000UL;
  const unsigned long d = s / 86400UL;
  const unsigned long h = (s % 86400UL) / 3600UL;
  const unsigned long m = (s % 3600UL) / 60UL;
  if (d > 0)      snprintf(buf, tam, "%lud %luh %lumin", d, h, m);
  else if (h > 0) snprintf(buf, tam, "%luh %lumin", h, m);
  else            snprintf(buf, tam, "%lumin", m);
}

// "ha 2h 10min, ha 1h 45min, ha 12min": da queda mais antiga para a mais
// recente. Sai vazio em ocorrencia comum e tambem com UMA queda so, porque
// ai o "ha X" da propria linha ja e o instante dela.
//
// A subtracao em uint32_t da o tempo certo mesmo que o millis() tenha
// voltado a zero entre a queda e agora.
inline void formatarQuedas(char* buf, size_t tam, const Ocorrencia& o,
                           uint32_t agora) {
  if (tam == 0) return;
  buf[0] = '\0';
  if (o.quedas < 2) return;

  size_t usado = 0;
  uint32_t n = o.quedas;
  if (n > (uint32_t)QUEDAS_GUARDADAS) {
    n = QUEDAS_GUARDADAS;
    usado = snprintf(buf, tam, "ultimas %d: ", QUEDAS_GUARDADAS);
  }
  for (uint32_t i = o.quedas - n; i != o.quedas && usado < tam; i++) {
    char t[24];
    formatarDuracao(t, sizeof(t), agora - o.quedaEm[i % QUEDAS_GUARDADAS]);
    usado += snprintf(buf + usado, tam - usado, "%sha %s",
                      i == o.quedas - n ? "" : ", ", t);
  }
}
