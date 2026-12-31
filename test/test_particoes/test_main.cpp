// Testes da divisao da flash (partitions.csv). Rodam no PC, sem placa.
//
// Existem porque um erro nesta tabela so aparece depois de gravado, e
// corrigir exige cabo: depois que a atualizacao pelo navegador existir, a
// divisao nao pode mais mudar sem abrir o aparelho.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

struct Particao {
  char     nome[17];
  char     tipo[8];
  char     subtipo[12];
  uint32_t inicio;
  uint32_t tamanho;
};

static Particao p[16];
static int      total;

// O "pio test" roda a partir da raiz do projeto.
static void ler() {
  total = 0;
  FILE* f = fopen("partitions.csv", "r");
  TEST_ASSERT_NOT_NULL_MESSAGE(f, "partitions.csv nao existe");
  char linha[160];
  while (total < 16 && fgets(linha, sizeof(linha), f)) {
    if (linha[0] == '#') continue;
    char inicio[16], tamanho[16];
    Particao& x = p[total];
    if (sscanf(linha, "%16[^,], %7[^,], %11[^,], %15[^,], %15[^,\n]", x.nome,
               x.tipo, x.subtipo, inicio, tamanho) != 5) continue;
    x.inicio  = (uint32_t)strtoul(inicio, NULL, 0);
    x.tamanho = (uint32_t)strtoul(tamanho, NULL, 0);
    total++;
  }
  fclose(f);
}

static const Particao& achar(const char* subtipo) {
  for (int i = 0; i < total; i++) {
    if (strcmp(p[i].subtipo, subtipo) == 0) return p[i];
  }
  TEST_FAIL_MESSAGE(subtipo);
  return p[0];
}

static void conferir(const char* subtipo, uint32_t inicio, uint32_t tamanho) {
  const Particao& x = achar(subtipo);
  TEST_ASSERT_EQUAL_HEX32_MESSAGE(inicio, x.inicio, subtipo);
  TEST_ASSERT_EQUAL_HEX32_MESSAGE(tamanho, x.tamanho, subtipo);
}

void setUp() { ler(); }
void tearDown() {}

// Estes tres nao podem sair do lugar: e o que deixa um firmware antigo ser
// gravado por cima sem apagar a configuracao.
void o_que_ja_existia_fica_no_lugar() {
  conferir("nvs", 0x9000, 0x5000);
  conferir("ota", 0xE000, 0x2000);
  TEST_ASSERT_EQUAL_HEX32(0x10000, achar("ota_0").inicio);
}

void dois_programas_iguais_e_o_log() {
  conferir("ota_0", 0x10000, 0x180000);
  conferir("ota_1", 0x190000, 0x180000);
  conferir("spiffs", 0x310000, 0xE0000);
}

void programas_alinhados_em_64_kb() {
  TEST_ASSERT_EQUAL_HEX32(0, achar("ota_0").inicio % 0x10000);
  TEST_ASSERT_EQUAL_HEX32(0, achar("ota_1").inicio % 0x10000);
}

void ninguem_se_sobrepoe_nem_passa_de_4_mb() {
  TEST_ASSERT_EQUAL_INT(6, total);
  for (int i = 0; i < total; i++) {
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(0, p[i].inicio % 0x1000, p[i].nome);
    TEST_ASSERT_TRUE_MESSAGE(p[i].inicio >= 0x9000, p[i].nome);
    TEST_ASSERT_TRUE_MESSAGE(p[i].inicio + p[i].tamanho <= 0x400000, p[i].nome);
    for (int j = i + 1; j < total; j++) {
      TEST_ASSERT_TRUE_MESSAGE(p[i].inicio + p[i].tamanho <= p[j].inicio ||
                               p[j].inicio + p[j].tamanho <= p[i].inicio, p[i].nome);
    }
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(o_que_ja_existia_fica_no_lugar);
  RUN_TEST(dois_programas_iguais_e_o_log);
  RUN_TEST(programas_alinhados_em_64_kb);
  RUN_TEST(ninguem_se_sobrepoe_nem_passa_de_4_mb);
  return UNITY_END();
}
