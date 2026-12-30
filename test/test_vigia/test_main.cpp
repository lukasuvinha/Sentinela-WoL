// Testes do escalonador: quem checar, quem acordar e quando. Relogio falso,
// codigo real. Rodam no PC: pio test -e native
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "vigia.h"

static const int MAX = 100;       // a simulacao passa do limite de proposito
static Vigilancia vs[MAX];
static Maquina    ms[MAX];
static Vigia      v;
static uint32_t   t;

static void montar(int total, uint16_t intervalo = 300, uint16_t boot = 60, uint32_t inicio = 0) {
  memset(ms, 0, sizeof(ms));
  for (int i = 0; i < total; i++) {
    snprintf(ms[i].nome, sizeof(ms[i].nome), "m%d", i);
    ms[i].mac[0] = 2; ms[i].mac[5] = (uint8_t)(i + 1);
    ms[i].bootSegundos = boot; ms[i].intervaloSegundos = intervalo;
  }
  t = inicio;
  iniciarVigia(v, vs, total, t);
}
void setUp() { montar(1); }
void tearDown() {}

static Passo passo() { return proximoPasso(v, t); }
static void espera(Acao a, int i) {
  const Passo p = passo();
  TEST_ASSERT_EQUAL_INT(a, p.acao);
  if (a != NADA) TEST_ASSERT_EQUAL_INT(i, p.maquina);
}
static Evento pinga(int i, ResultadoPing r) { return aoPingar(v, i, ms[i], r, t); }

// ---- uma maquina: tudo como antes ----
void uma_maquina_no_ar_segue_o_intervalo() {
  espera(PINGAR, 0);
  TEST_ASSERT_EQUAL_INT(JA_ESTAVA_NO_AR, pinga(0, PING_RESPONDEU));
  t += 299999; espera(NADA, 0);
  t += 1;      espera(PINGAR, 0);
  TEST_ASSERT_EQUAL_INT(CONTINUA_NO_AR, pinga(0, PING_RESPONDEU));
}
void uma_maquina_fora_tres_rapidas_e_depois_5_min() {
  pinga(0, PING_RESPONDEU);
  t += 300000;
  TEST_ASSERT_EQUAL_INT(CAIU, pinga(0, PING_SEM_RESPOSTA));
  for (int n = 1; n <= 6; n++) {
    espera(ACORDAR, 0);
    TEST_ASSERT_EQUAL_INT(n, aoAcordar(v, 0, ms[0], t));
    const uint32_t ate = n <= 3 ? 60000 : 300000;
    t += ate - 1; espera(NADA, 0);
    t += 1;       espera(PINGAR, 0);
    if (n < 6) TEST_ASSERT_EQUAL_INT(CONTINUA_FORA, pinga(0, PING_SEM_RESPOSTA));
  }
  TEST_ASSERT_EQUAL_INT(SUBIU, pinga(0, PING_RESPONDEU));
  TEST_ASSERT_EQUAL_INT(0, vs[0].tentativasWol);
  TEST_ASSERT_EQUAL_INT(6, vs[0].subiuApos);
  TEST_ASSERT_EQUAL_INT(6, vs[0].wolTotal);
}
// LIM-05: intervalo curto nao vira martelada em maquina desligada.
void fora_do_ar_ignora_o_intervalo_curto() {
  montar(1, 10, 90);
  int wol = 0, pings = 0;
  while (t < 3600000) {
    const Passo p = passo();
    if (p.acao == PINGAR) { pings++; pinga(0, PING_SEM_RESPOSTA); }
    if (p.acao == ACORDAR) { wol++; aoAcordar(v, 0, ms[0], t); }
    t += 50;
  }
  TEST_ASSERT_TRUE(wol <= 15 && pings <= 16);
}

// ---- varias ----
void so_a_que_caiu_e_acordada() {
  montar(4);
  for (int i = 0; i < 4; i++) pinga(i, PING_RESPONDEU);
  int acordou[4] = {0};
  for (; t < 1800000; t += 50) {
    const Passo p = passo();
    if (p.acao == PINGAR) pinga(p.maquina, p.maquina == 2 ? PING_SEM_RESPOSTA : PING_RESPONDEU);
    if (p.acao == ACORDAR) { acordou[p.maquina]++; aoAcordar(v, p.maquina, ms[p.maquina], t); }
  }
  TEST_ASSERT_EQUAL_INT(0, acordou[0] + acordou[1] + acordou[3]);
  TEST_ASSERT_TRUE(acordou[2] >= 5);
}
void cada_uma_no_seu_intervalo() {
  montar(2);
  ms[0].intervaloSegundos = 30; ms[1].intervaloSegundos = 600;
  int n[2] = {0};
  for (; t < 3600000; t += 50) {
    const Passo p = passo();
    if (p.acao == PINGAR) { n[p.maquina]++; pinga(p.maquina, PING_RESPONDEU); }
  }
  TEST_ASSERT_INT_WITHIN(1, 120, n[0]);
  TEST_ASSERT_INT_WITHIN(1, 6, n[1]);
}
void doze_segundos_entre_maquinas_diferentes() {
  montar(3);
  for (int i = 0; i < 3; i++) pinga(i, PING_SEM_RESPOSTA);
  espera(ACORDAR, 0); aoAcordar(v, 0, ms[0], t);
  espera(NADA, 0);
  t += 11999; espera(NADA, 0);
  t += 1;     espera(ACORDAR, 1); aoAcordar(v, 1, ms[1], t);
  t += 11999; espera(NADA, 0);
  t += 1;     espera(ACORDAR, 2);
}
// A folga da mesma maquina nao e passe livre: com boot de 10 s ela voltava
// antes dos 12 s e passava na frente de quem ja esperava.
void quem_ja_foi_acordada_nao_fura_a_fila() {
  montar(2, 300, 10);
  pinga(0, PING_SEM_RESPOSTA); pinga(1, PING_SEM_RESPOSTA);
  aoAcordar(v, 0, ms[0], t);
  t += 10000; espera(PINGAR, 0); pinga(0, PING_SEM_RESPOSTA);
  espera(NADA, 0);
  t += 2000; espera(ACORDAR, 1);
}
void sozinha_nao_espera_os_12_segundos() {
  montar(1, 300, 10);
  pinga(0, PING_SEM_RESPOSTA); aoAcordar(v, 0, ms[0], t);
  t += 10000; pinga(0, PING_SEM_RESPOSTA);
  espera(ACORDAR, 0);
}
// Uma na fila de acordar nao pode parar a checagem das outras.
void fila_de_acordar_nao_segura_os_pings() {
  montar(3);
  pinga(0, PING_SEM_RESPOSTA); pinga(1, PING_SEM_RESPOSTA); pinga(2, PING_RESPONDEU);
  aoAcordar(v, 0, ms[0], t);
  vs[2].intervalo = 1000; t += 1000;
  espera(PINGAR, 2);
}
void a_mais_atrasada_vem_primeiro() {
  montar(3);
  for (int i = 0; i < 3; i++) pinga(i, PING_RESPONDEU);
  vs[0].intervalo = 5000; vs[1].intervalo = 1000; vs[2].intervalo = 3000;
  t += 6000;
  espera(PINGAR, 1); pinga(1, PING_RESPONDEU);
  espera(PINGAR, 2); pinga(2, PING_RESPONDEU);
  espera(PINGAR, 0);
}
void tudo_vale_na_virada_do_relogio() {
  montar(2, 300, 60, 0xFFFFFFFFu - 5000);          // vira em 5 s
  pinga(0, PING_SEM_RESPOSTA); pinga(1, PING_SEM_RESPOSTA);
  espera(ACORDAR, 0); aoAcordar(v, 0, ms[0], t);
  espera(NADA, 0);
  t += 11999; espera(NADA, 0);                     // ja virou
  t += 1;     espera(ACORDAR, 1); aoAcordar(v, 1, ms[1], t);
  t += 47999; espera(NADA, 0);
  t += 1;     espera(PINGAR, 0);
}

// ---- achados da verificacao da fase 2 ----
void pausar_no_meio_do_ping_nao_acorda() {
  // O ping atende a pagina por dentro: a pausa pode chegar antes do resultado.
  montar(2);
  pinga(0, PING_RESPONDEU); pinga(1, PING_RESPONDEU);
  t += 300000; espera(PINGAR, 0);
  pausar(v, 0, t); t += 3400;
  TEST_ASSERT_EQUAL_INT(CAIU, pinga(0, PING_SEM_RESPOSTA));
  for (uint32_t fim = t + PAUSA_MS - 3400; t < fim - 1000; t += 1000) {
    const Passo p = passo();
    if (p.acao != NADA) { TEST_ASSERT_EQUAL_INT(1, p.maquina); pinga(1, PING_RESPONDEU); }
  }
  // Acabou a pausa: volta a ser checada, e ai sim acordada.
  t += 1000; espera(PAUSA_ACABOU, 0);
  espera(PINGAR, 0);
  pinga(0, PING_SEM_RESPOSTA); espera(ACORDAR, 0);
}
void falha_local_segura_os_pings_de_todas() {
  montar(12);
  uint32_t inicio = t; int falhas = 0;
  for (;; t += 50) {
    const Passo p = passo();
    if (p.acao != PINGAR) continue;
    falhas++;
    if (pinga(p.maquina, PING_FALHA_LOCAL) == HORA_DE_REINICIAR) break;
  }
  TEST_ASSERT_EQUAL_INT(3, falhas);
  TEST_ASSERT_EQUAL_UINT32(20000, t - inicio);     // como com uma maquina
}
void falha_local_nao_segura_quem_espera_o_pacote() {
  montar(2);
  pinga(0, PING_SEM_RESPOSTA); pinga(1, PING_FALHA_LOCAL);
  espera(ACORDAR, 0);
}

// ---- falha local ----
void falha_local_nao_mexe_na_maquina() {
  pinga(0, PING_RESPONDEU);
  t += 300000;
  const uint32_t desde = vs[0].estadoDesde;
  TEST_ASSERT_EQUAL_INT(FALHA_LOCAL, pinga(0, PING_FALHA_LOCAL));
  TEST_ASSERT_EQUAL_INT(ONLINE, vs[0].estado);
  TEST_ASSERT_EQUAL_UINT32(desde, vs[0].estadoDesde);
  espera(NADA, 0);                                 // nenhum WoL
  t += 10000; espera(PINGAR, 0);
}
void so_tres_falhas_seguidas_reiniciam() {
  montar(3);
  TEST_ASSERT_EQUAL_INT(FALHA_LOCAL, pinga(0, PING_FALHA_LOCAL));
  TEST_ASSERT_EQUAL_INT(FALHA_LOCAL, pinga(1, PING_FALHA_LOCAL));
  pinga(2, PING_SEM_RESPOSTA);                     // o ping funcionou: zera
  TEST_ASSERT_EQUAL_INT(FALHA_LOCAL, pinga(0, PING_FALHA_LOCAL));
  TEST_ASSERT_EQUAL_INT(FALHA_LOCAL, pinga(1, PING_FALHA_LOCAL));
  TEST_ASSERT_EQUAL_INT(HORA_DE_REINICIAR, pinga(2, PING_FALHA_LOCAL));
}

// ---- pausa ----
void pausada_nao_e_checada_nem_acordada_e_volta_sozinha() {
  montar(2);
  pinga(0, PING_SEM_RESPOSTA); pinga(1, PING_RESPONDEU);
  pausar(v, 0, t);                                 // ja estava na fila de acordar
  const uint32_t fim = t + 12u * 3600u * 1000u;
  for (; t < fim; t += 50) {
    const Passo p = passo();
    TEST_ASSERT_FALSE(p.acao != NADA && p.maquina == 0);
    if (p.acao == PINGAR) pinga(1, PING_RESPONDEU);
  }
  // A outra pode estar na vez; a volta sai antes dela.
  espera(PAUSA_ACABOU, 0);
  espera(PINGAR, 0);
}
void retomar_antes_da_hora() {
  pausar(v, 0, t); t += 1000; espera(NADA, 0);
  retomar(v, 0, t); espera(PINGAR, 0);
}
void pausa_atravessa_o_reinicio() {
  montar(3);
  pausar(v, 1, t); t += 3600000;                   // 1 h depois, reinicia
  PausasGuardadas g; memset(&g, 0xA5, sizeof(g));
  guardarPausas(g, v, ms, t);
  Maquina x = ms[0]; ms[0] = ms[1]; ms[1] = x;     // e a ordem da lista mudou
  iniciarVigia(v, vs, 3, 0);
  TEST_ASSERT_EQUAL_INT(1, restaurarPausas(g, v, ms, 0));
  TEST_ASSERT_TRUE(vs[0].pausada);
  TEST_ASSERT_FALSE(vs[1].pausada || vs[2].pausada);
  t = 11u * 3600u * 1000u - 1; for (int i = 1; i < 3; i++) pinga(i, PING_RESPONDEU);
  espera(NADA, 0); t++; espera(PAUSA_ACABOU, 0);
}
void ataque_ou_lixo_na_memoria_de_pausas() {
  PausasGuardadas g;
  for (int lixo = 0; lixo < 256; lixo++) {
    memset(&g, lixo, sizeof(g));
    TEST_ASSERT_EQUAL_INT(0, restaurarPausas(g, v, ms, 0));
  }
  pausar(v, 0, t); guardarPausas(g, v, ms, t);
  for (size_t i = 0; i < sizeof(g) * 8; i++) {
    PausasGuardadas x = g; ((uint8_t*)&x)[i / 8] ^= (uint8_t)(1 << (i % 8));
    iniciarVigia(v, vs, 1, 0);
    TEST_ASSERT_EQUAL_INT(0, restaurarPausas(x, v, ms, 0));
  }
  // Soma certa e pausa eterna: vale no maximo 12 h.
  g.restanteMs[0] = 0xFFFFFFFFu; g.soma = somaDasPausas(g);
  iniciarVigia(v, vs, 1, 0);
  TEST_ASSERT_EQUAL_INT(0, restaurarPausas(g, v, ms, 0));
  TEST_ASSERT_FALSE(vs[0].pausada);
}

// ---- simulacao: LIM-03, LIM-04 e VIG-06 ----
// Tempos medidos na placa: 1,8 s no ar, 3,4 s fora, 0,6 s para os pacotes.
struct Medida { double ocupada; uint32_t maiorAtraso; int esquecidas; uint32_t menorEspaco; int acordadas; uint32_t maiorFila; };
static Medida simular(int total, int seg, int boot, bool foraDoAr, uint32_t horas) {
  montar(total, (uint16_t)seg, (uint16_t)boot);
  Medida r = {0, 0, 0, 0xFFFFFFFFu, 0, 0};
  static uint32_t ultimoPing[MAX]; static int wol[MAX];
  memset(ultimoPing, 0, sizeof(ultimoPing)); memset(wol, 0, sizeof(wol));
  uint32_t gasto = 0, wolAntes = 0; bool houve = false;
  const uint32_t fim = horas * 3600000u;
  while (t < fim) {
    const Passo p = passo();
    if (p.acao == PINGAR) {
      const Vigilancia& x = vs[p.maquina];
      const uint32_t atraso = t - x.ultimaVerificacao - x.intervalo;
      if (atraso > r.maiorAtraso) r.maiorAtraso = atraso;
      const uint32_t d = foraDoAr ? 3400 : 1800; t += d; gasto += d;
      ultimoPing[p.maquina] = t;
      pinga(p.maquina, foraDoAr ? PING_SEM_RESPOSTA : PING_RESPONDEU);
    } else if (p.acao == ACORDAR) {
      if (t - vs[p.maquina].querDesde > r.maiorFila) r.maiorFila = t - vs[p.maquina].querDesde;
      if (houve && t - wolAntes < r.menorEspaco) r.menorEspaco = t - wolAntes;
      t += 600; gasto += 600; houve = true;
      if (wol[p.maquina]++ == 0) r.acordadas++;
      aoAcordar(v, p.maquina, ms[p.maquina], t); wolAntes = t;
    }
    t += 50;
  }
  for (int i = 0; i < total; i++) if (ultimoPing[i] == 0 || ultimoPing[i] + 3600000u < fim) r.esquecidas++;
  r.ocupada = 100.0 * gasto / fim;
  return r;
}
void doze_fora_todas_checadas_e_acordadas_com_folga() {
  char linha[120];
  for (int boot = 10; boot <= 600; boot += 59) {
    const Medida r = simular(12, 120, boot, true, 4);
    TEST_ASSERT_EQUAL_INT(0, r.esquecidas);
    TEST_ASSERT_EQUAL_INT(12, r.acordadas);
    TEST_ASSERT_TRUE(r.menorEspaco >= 12000);
    TEST_ASSERT_TRUE(r.ocupada < 50);
    snprintf(linha, sizeof(linha), "boot %d s: fila de acordar %lu ms, ocupada %.0f%%", boot, (unsigned long)r.maiorFila, r.ocupada);
    TEST_MESSAGE(linha);
    // 11 na frente, cada uma com 12 s mais um ping que pode estar no meio.
    TEST_ASSERT_TRUE(r.maiorFila <= 11 * 16000);
  }
}
void sobrecarga_atrasa_mas_nao_esquece() {
  const int totais[] = {12, 20, 30, 35, 50, 75, 100};
  char linha[160];
  for (int fora = 0; fora < 2; fora++) {
    for (int i = 0; i < 7; i++) {
      const Medida r = simular(totais[i], 120, 60, fora, 8);
      snprintf(linha, sizeof(linha), "%3d maquinas %s: ocupada %.0f%%, maior atraso %lu s, fila de acordar %lu s, esquecidas %d",
               totais[i], fora ? "fora " : "no ar", r.ocupada, (unsigned long)(r.maiorAtraso / 1000), (unsigned long)(r.maiorFila / 1000), r.esquecidas);
      TEST_MESSAGE(linha);
      TEST_ASSERT_EQUAL_INT(0, r.esquecidas);
      if (fora) TEST_ASSERT_TRUE(r.menorEspaco >= 12000);
    }
  }
}
// Todo intervalo permitido pela cota tem que caber no tempo.
void a_cota_garante_folga_em_todo_intervalo() {
  const int casos[][2] = {{10, 1}, {20, 2}, {30, 3}, {45, 4}, {60, 6}, {90, 9}, {120, 12}};
  for (int i = 0; i < 7; i++) {
    for (int fora = 0; fora < 2; fora++) {
      const Medida r = simular(casos[i][1], casos[i][0], 60, fora, 4);
      TEST_ASSERT_TRUE(r.ocupada < 50);
      TEST_ASSERT_TRUE(r.maiorAtraso < 40000);
    }
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(uma_maquina_no_ar_segue_o_intervalo);
  RUN_TEST(uma_maquina_fora_tres_rapidas_e_depois_5_min);
  RUN_TEST(fora_do_ar_ignora_o_intervalo_curto);
  RUN_TEST(so_a_que_caiu_e_acordada);
  RUN_TEST(cada_uma_no_seu_intervalo);
  RUN_TEST(doze_segundos_entre_maquinas_diferentes);
  RUN_TEST(quem_ja_foi_acordada_nao_fura_a_fila);
  RUN_TEST(sozinha_nao_espera_os_12_segundos);
  RUN_TEST(fila_de_acordar_nao_segura_os_pings);
  RUN_TEST(a_mais_atrasada_vem_primeiro);
  RUN_TEST(tudo_vale_na_virada_do_relogio);
  RUN_TEST(pausar_no_meio_do_ping_nao_acorda);
  RUN_TEST(falha_local_segura_os_pings_de_todas);
  RUN_TEST(falha_local_nao_segura_quem_espera_o_pacote);
  RUN_TEST(falha_local_nao_mexe_na_maquina);
  RUN_TEST(so_tres_falhas_seguidas_reiniciam);
  RUN_TEST(pausada_nao_e_checada_nem_acordada_e_volta_sozinha);
  RUN_TEST(retomar_antes_da_hora);
  RUN_TEST(pausa_atravessa_o_reinicio);
  RUN_TEST(ataque_ou_lixo_na_memoria_de_pausas);
  RUN_TEST(doze_fora_todas_checadas_e_acordadas_com_folga);
  RUN_TEST(sobrecarga_atrasa_mas_nao_esquece);
  RUN_TEST(a_cota_garante_folga_em_todo_intervalo);
  return UNITY_END();
}
