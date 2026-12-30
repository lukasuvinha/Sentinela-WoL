// Testes do historico. Rodam no PC, sem placa: pio test -e native
#include <string.h>
#include <unity.h>

#include "historico.h"

static Historico h;
static char lista[QUEDAS_TEXTO];
static const uint32_t MIN  = 60UL * 1000UL;
static const uint32_t HORA = 60UL * MIN;

void setUp() { memset(&h, 0, sizeof(h)); }
void tearDown() {}

static void comum(uint32_t agora, const char* formato, ...) {
  va_list args;
  va_start(args, formato);
  registrarEm(h, agora, formato, args);
  va_end(args);
}

static void oscilar(uint32_t quando, uint32_t levouSeg) {
  registrarQuedaWifi(h, quando);
  registrarVoltaWifi(h, quando + levouSeg * 1000UL, levouSeg);
}

static const char* quedas(int i, uint32_t agora) {
  formatarQuedas(lista, sizeof(lista), ocorrencia(h, i), agora);
  return lista;
}

void uma_queda_vira_uma_linha_sem_lista() {
  registrarQuedaWifi(h, 1000);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu - reconectando", ocorrencia(h, 0).texto);
  registrarVoltaWifi(h, 5000, 4);
  TEST_ASSERT_EQUAL_INT(1, h.total);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu - voltou apos 4 s", ocorrencia(h, 0).texto);
  TEST_ASSERT_EQUAL_STRING("", quedas(0, 5000));
}

void quedas_seguidas_viram_uma_linha_com_os_tempos() {
  const uint32_t agora = 3 * HORA;
  oscilar(agora - (2 * HORA + 10 * MIN), 2);
  oscilar(agora - (1 * HORA + 45 * MIN), 31);
  registrarQuedaWifi(h, agora - 12 * MIN);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu 3 vezes - reconectando", ocorrencia(h, 0).texto);
  registrarVoltaWifi(h, agora - 11 * MIN, 5);

  TEST_ASSERT_EQUAL_INT(1, h.total);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu 3 vezes - pior volta 31 s", ocorrencia(h, 0).texto);
  TEST_ASSERT_EQUAL_STRING("ha 2h 10min, ha 1h 45min, ha 12min", quedas(0, agora));
  // O "ha X" da linha e o da ultima queda.
  TEST_ASSERT_EQUAL_UINT32(agora - 12 * MIN, ocorrencia(h, 0).quando);
}

void outra_ocorrencia_no_meio_separa_as_sequencias() {
  oscilar(1 * MIN, 1);
  oscilar(2 * MIN, 1);
  comum(3 * MIN, "%s parou de responder", "servidor");
  oscilar(4 * MIN, 1);
  TEST_ASSERT_EQUAL_INT(3, h.total);
  TEST_ASSERT_EQUAL_UINT32(1, ocorrencia(h, 0).quedas);
  TEST_ASSERT_EQUAL_STRING("servidor parou de responder", ocorrencia(h, 1).texto);
  TEST_ASSERT_EQUAL_UINT32(2, ocorrencia(h, 2).quedas);
  TEST_ASSERT_EQUAL_STRING("ha 9min, ha 8min", quedas(2, 10 * MIN));
}

void muitas_quedas_nao_apagam_o_resto() {
  comum(0, "servidor parou de responder");
  for (uint32_t i = 1; i <= 500; i++) oscilar(i * MIN, 1);
  TEST_ASSERT_EQUAL_INT(2, h.total);
  TEST_ASSERT_EQUAL_STRING("servidor parou de responder", ocorrencia(h, 1).texto);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu 500 vezes - pior volta 1 s", ocorrencia(h, 0).texto);
}

void com_20_quedas_a_lista_tem_todas() {
  for (uint32_t i = 1; i <= 20; i++) oscilar(i * MIN, 1);
  quedas(0, 21 * MIN);
  TEST_ASSERT_EQUAL_INT(0, strncmp(lista, "ha 20min, ha 19min, ", 20));
  TEST_ASSERT_NULL(strstr(lista, "ultimas"));
}

void com_21_a_mais_antiga_sai_da_lista_mas_conta() {
  for (uint32_t i = 1; i <= 21; i++) oscilar(i * MIN, 1);
  TEST_ASSERT_EQUAL_UINT32(21, ocorrencia(h, 0).quedas);
  quedas(0, 22 * MIN);
  // A primeira queda seria "ha 21min".
  TEST_ASSERT_EQUAL_INT(0, strncmp(lista, "ultimas 20: ha 20min, ", 22));
  TEST_ASSERT_EQUAL_STRING(", ha 2min, ha 1min", lista + strlen(lista) - 18);
  int itens = 0;
  for (const char* p = lista; (p = strstr(p, "ha ")) != NULL; p++) itens++;
  TEST_ASSERT_EQUAL_INT(20, itens);
}

void historico_cheio_descarta_a_mais_antiga() {
  for (int i = 0; i < HISTORICO_TAMANHO + 5; i++) comum(i, "evento %d", i);
  TEST_ASSERT_EQUAL_INT(HISTORICO_TAMANHO, h.total);
  TEST_ASSERT_EQUAL_STRING("evento 68", ocorrencia(h, 0).texto);
  TEST_ASSERT_EQUAL_STRING("evento 5", ocorrencia(h, HISTORICO_TAMANHO - 1).texto);
}

void agrupa_tambem_na_virada_do_vetor() {
  // A linha de quedas cai na ultima posicao, e "proximo" volta a zero.
  for (int i = 0; i < HISTORICO_TAMANHO - 1; i++) comum(i, "evento %d", i);
  oscilar(1 * MIN, 1);
  TEST_ASSERT_EQUAL_INT(0, h.proximo);
  oscilar(2 * MIN, 1);
  TEST_ASSERT_EQUAL_INT(HISTORICO_TAMANHO, h.total);
  TEST_ASSERT_EQUAL_UINT32(2, ocorrencia(h, 0).quedas);
  TEST_ASSERT_EQUAL_STRING("evento 0", ocorrencia(h, HISTORICO_TAMANHO - 1).texto);
}

void posicao_reaproveitada_nao_herda_quedas() {
  oscilar(1, 1);
  oscilar(2, 9);
  for (int i = 0; i < HISTORICO_TAMANHO; i++) comum(i, "evento %d", i);
  for (int i = 0; i < HISTORICO_TAMANHO; i++)
    TEST_ASSERT_EQUAL_UINT32(0, ocorrencia(h, i).quedas);
  oscilar(3 * MIN, 1);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi caiu - voltou apos 1 s", ocorrencia(h, 0).texto);
}

void relogio_volta_a_zero_no_meio_da_sequencia() {
  const uint32_t antes = (uint32_t)0 - 30 * MIN;   // 30 min antes do estouro
  oscilar(antes, 1);
  oscilar(10 * MIN, 1);                    // 10 min depois dele
  TEST_ASSERT_EQUAL_INT(1, h.total);
  TEST_ASSERT_EQUAL_STRING("ha 1h 0min, ha 20min", quedas(0, 30 * MIN));
}

void volta_sem_queda_ganha_linha_propria() {
  registrarVoltaWifi(h, 0, 3);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi reconectado apos 3 s", ocorrencia(h, 0).texto);
  registrarQuedaWifi(h, 1);
  comum(2, "evento");
  registrarVoltaWifi(h, 3, 7);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi reconectado apos 7 s", ocorrencia(h, 0).texto);
  TEST_ASSERT_EQUAL_INT(4, h.total);
}

void pior_caso_cabe_nos_buffers() {
  Ocorrencia& o = novaOcorrencia(h, 0);
  o.quedas = 4000000000UL;
  o.piorVoltaSeg = 0xFFFFFFFFUL;
  // 49d 16h 59min, a duracao mais comprida que cabe em 32 bits.
  const uint32_t agora = ((49UL * 24 + 16) * 60 + 59) * MIN;
  for (int i = 0; i < QUEDAS_GUARDADAS; i++) o.quedaEm[i] = 0;
  escreverTextoQuedas(o);
  TEST_ASSERT_NOT_NULL(strstr(o.texto, " s"));   // o fim nao foi cortado
  quedas(0, agora);
  TEST_ASSERT_EQUAL_STRING("ha 49d 16h 59min", lista + strlen(lista) - 16);
  TEST_ASSERT_EQUAL_INT(12 + 20 * 18 - 2, (int)strlen(lista));
}

void buffer_curto_corta_sem_estourar() {
  for (uint32_t i = 1; i <= 30; i++) oscilar(i * MIN, 1);
  char curto[17];
  memset(curto, 'X', sizeof(curto));
  formatarQuedas(curto, 16, ocorrencia(h, 0), HORA);
  TEST_ASSERT_EQUAL_INT(15, (int)strlen(curto));
  TEST_ASSERT_EQUAL_CHAR('X', curto[16]);
}

void quantas_aparecem_cresce_com_as_maquinas() {
  TEST_ASSERT_EQUAL_INT(0, ocorrenciasVisiveis(h, 1));
  for (int i = 0; i < 500; i++) comum(i, "evento %d", i);
  TEST_ASSERT_EQUAL_INT(20, ocorrenciasVisiveis(h, 1));   // como sempre foi
  TEST_ASSERT_EQUAL_INT(24, ocorrenciasVisiveis(h, 2));
  TEST_ASSERT_EQUAL_INT(64, ocorrenciasVisiveis(h, 12));
  TEST_ASSERT_EQUAL_INT(HISTORICO_TAMANHO, ocorrenciasVisiveis(h, 100));
  TEST_ASSERT_EQUAL_INT(20, ocorrenciasVisiveis(h, 0));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(uma_queda_vira_uma_linha_sem_lista);
  RUN_TEST(quedas_seguidas_viram_uma_linha_com_os_tempos);
  RUN_TEST(outra_ocorrencia_no_meio_separa_as_sequencias);
  RUN_TEST(muitas_quedas_nao_apagam_o_resto);
  RUN_TEST(com_20_quedas_a_lista_tem_todas);
  RUN_TEST(com_21_a_mais_antiga_sai_da_lista_mas_conta);
  RUN_TEST(historico_cheio_descarta_a_mais_antiga);
  RUN_TEST(agrupa_tambem_na_virada_do_vetor);
  RUN_TEST(posicao_reaproveitada_nao_herda_quedas);
  RUN_TEST(relogio_volta_a_zero_no_meio_da_sequencia);
  RUN_TEST(volta_sem_queda_ganha_linha_propria);
  RUN_TEST(pior_caso_cabe_nos_buffers);
  RUN_TEST(buffer_curto_corta_sem_estourar);
  RUN_TEST(quantas_aparecem_cresce_com_as_maquinas);
  return UNITY_END();
}
