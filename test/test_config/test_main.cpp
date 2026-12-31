// Testes do formato da configuracao salva. Rodam no PC: pio test -e native
//
// Os de nome "ataque_" supoem alguem que escreveu na flash E refez a soma de
// conferencia: a soma pega acidente, quem pega ataque e a validacao.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "configuracao.h"

static Config  c;
static uint8_t b[CONFIG_BYTES_MAX];

static void maquina(int i, const char* nome) {
  Maquina& m = c.maquinas[i];
  snprintf(m.nome, sizeof(m.nome), "%s", nome);
  const uint8_t ip[4]  = {192, 0, 2, (uint8_t)(100 + i)};
  const uint8_t mac[6] = {0x02, 0, 0, 0, 0, (uint8_t)(i + 1)};
  memcpy(m.ip, ip, 4);
  memcpy(m.mac, mac, 6);
  m.bootSegundos = (uint16_t)(90 + i);
  m.intervaloSegundos = (uint16_t)(300 + i);
}

static void preencher(int total) {
  memset(&c, 0, sizeof(c));
  strcpy(c.ssid, "rede-de-teste");
  strcpy(c.senha, "senha-ficticia");
  const uint8_t ip[4] = {192, 0, 2, 197}, gw[4] = {192, 0, 2, 1}, ms[4] = {255, 255, 255, 0};
  memcpy(c.ip, ip, 4);
  memcpy(c.gateway, gw, 4);
  memcpy(c.mascara, ms, 4);
  c.total = (uint8_t)total;
  for (int i = 0; i < total && i < MAQUINAS_MAX; i++) {
    char nome[16];
    snprintf(nome, sizeof(nome), "maquina-%d", i);
    maquina(i, nome);
  }
}

static void refazerSoma(int n) { escrever32(b + n - 4, crc32(b, n - 4)); }

static LeituraConfig ler(int n, Config* saida = NULL) {
  static Config lida;
  uint32_t ordem, impressao;
  return desmontarConfig(b, n, saida ? *saida : lida, ordem, impressao);
}

void setUp() { preencher(1); }
void tearDown() {}

// ---- caminho feliz ----
void soma_confere_com_o_valor_conhecido() {
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc32((const uint8_t*)"123456789", 9));
}
static void idaEVolta(int total) {
  preencher(total);
  const int n = montarConfig(b, sizeof(b), c, 7, 0xAABBCCDD);
  TEST_ASSERT_TRUE(n > 0);
  Config lida;
  memset(&lida, 0xEE, sizeof(lida));
  uint32_t ordem = 0, impressao = 0;
  TEST_ASSERT_EQUAL_INT(CONFIG_BOA, desmontarConfig(b, n, lida, ordem, impressao));
  TEST_ASSERT_EQUAL_UINT32(7, ordem);
  TEST_ASSERT_EQUAL_HEX32(0xAABBCCDD, impressao);
  TEST_ASSERT_EQUAL_STRING(c.ssid, lida.ssid);
  TEST_ASSERT_EQUAL_STRING(c.senha, lida.senha);
  TEST_ASSERT_EQUAL_MEMORY(c.ip, lida.ip, 4);
  TEST_ASSERT_EQUAL_MEMORY(c.gateway, lida.gateway, 4);
  TEST_ASSERT_EQUAL_MEMORY(c.mascara, lida.mascara, 4);
  TEST_ASSERT_EQUAL_INT(total, lida.total);
  for (int i = 0; i < total; i++) {
    TEST_ASSERT_EQUAL_STRING(c.maquinas[i].nome, lida.maquinas[i].nome);
    TEST_ASSERT_EQUAL_MEMORY(c.maquinas[i].ip, lida.maquinas[i].ip, 4);
    TEST_ASSERT_EQUAL_MEMORY(c.maquinas[i].mac, lida.maquinas[i].mac, 6);
    TEST_ASSERT_EQUAL_UINT16(c.maquinas[i].bootSegundos, lida.maquinas[i].bootSegundos);
    TEST_ASSERT_EQUAL_UINT16(c.maquinas[i].intervaloSegundos, lida.maquinas[i].intervaloSegundos);
  }
}
void ida_e_volta_com_uma_e_com_doze() { idaEVolta(1); idaEVolta(12); }

void limites_que_valem() {
  strcpy(c.ssid, "x");
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  memset(c.ssid, 'x', 32);
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.senha[0] = '\0';                       // rede aberta
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  strcpy(c.senha, "12345678");
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  memset(c.senha, 'z', 63);
  c.senha[63] = '\0';
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  memset(c.senha, 'a', 64);                // chave ja calculada, em hexadecimal
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  strcpy(c.maquinas[0].nome, "123456789012345678");
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  strcpy(c.maquinas[0].nome, "R&D <sala> d'agua");   // a pagina escapa
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.gateway[0] = 10;                       // fora da rede: funciona hoje
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.maquinas[0].bootSegundos = 10;
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.maquinas[0].bootSegundos = 600;
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
}

// ---- entrada ruim ----
void rede_invalida_e_recusada() {
  c.ssid[0] = '\0';
  TEST_ASSERT_EQUAL_INT(CFG_SSID, validarConfig(c));
  preencher(1); strcpy(c.senha, "1234567");
  TEST_ASSERT_EQUAL_INT(CFG_SENHA, validarConfig(c));
  preencher(1); memset(c.senha, 'z', 64);
  TEST_ASSERT_EQUAL_INT(CFG_SENHA, validarConfig(c));
  const uint8_t mascaras[][4] = {{0, 0, 0, 0}, {255, 0, 255, 0}, {255, 255, 255, 255}, {255, 255, 255, 254}, {0, 255, 255, 255}};
  for (int i = 0; i < 5; i++) {
    preencher(1); memcpy(c.mascara, mascaras[i], 4);
    TEST_ASSERT_EQUAL_INT(CFG_MASCARA, validarConfig(c));
  }
}
void endereco_impossivel_e_recusado() {
  const uint8_t ips[][4] = {{0, 0, 0, 0}, {0, 1, 2, 3}, {127, 0, 0, 1}, {224, 0, 0, 1}, {255, 255, 255, 255}};
  for (int i = 0; i < 5; i++) {
    preencher(1); memcpy(c.maquinas[0].ip, ips[i], 4);
    TEST_ASSERT_EQUAL_INT(CFG_IP_MAQUINA, validarConfig(c));
    preencher(1); memcpy(c.ip, ips[i], 4);
    TEST_ASSERT_EQUAL_INT(CFG_IP_PLACA, validarConfig(c));
    preencher(1); memcpy(c.gateway, ips[i], 4);
    TEST_ASSERT_EQUAL_INT(CFG_GATEWAY, validarConfig(c));
  }
  // Pingar a si mesma responderia sempre: a maquina nunca seria acordada.
  preencher(1); memcpy(c.maquinas[0].ip, c.ip, 4);
  TEST_ASSERT_EQUAL_INT(CFG_IP_MAQUINA, validarConfig(c));
}
void mac_impossivel_e_recusado() {
  const uint8_t macs[][6] = {{0, 0, 0, 0, 0, 0}, {255, 255, 255, 255, 255, 255}, {0x01, 0, 0x5E, 0, 0, 1}};
  for (int i = 0; i < 3; i++) {
    preencher(1); memcpy(c.maquinas[0].mac, macs[i], 6);
    TEST_ASSERT_EQUAL_INT(CFG_MAC, validarConfig(c));
  }
}
void maquina_invalida_e_recusada() {
  c.maquinas[0].nome[0] = '\0';
  TEST_ASSERT_EQUAL_INT(CFG_NOME, validarConfig(c));
  strcpy(c.maquinas[0].nome, "a\nb");
  TEST_ASSERT_EQUAL_INT(CFG_NOME, validarConfig(c));
  strcpy(c.maquinas[0].nome, "a\x7F");
  TEST_ASSERT_EQUAL_INT(CFG_NOME, validarConfig(c));
  const uint16_t boots[] = {0, 9, 601, 65535};
  for (int i = 0; i < 4; i++) {
    preencher(1); c.maquinas[0].bootSegundos = boots[i];
    TEST_ASSERT_EQUAL_INT(CFG_BOOT, validarConfig(c));
  }
}
void repetidos_sao_recusados() {
  preencher(3); strcpy(c.maquinas[2].nome, c.maquinas[0].nome);
  TEST_ASSERT_EQUAL_INT(CFG_REPETIDA, validarConfig(c));
  preencher(3); memcpy(c.maquinas[2].ip, c.maquinas[0].ip, 4);
  TEST_ASSERT_EQUAL_INT(CFG_REPETIDA, validarConfig(c));
  preencher(3); memcpy(c.maquinas[2].mac, c.maquinas[1].mac, 6);
  TEST_ASSERT_EQUAL_INT(CFG_REPETIDA, validarConfig(c));
}

// ---- cota de checagens ----
static ErroConfig comIntervalos(int total, int segundos) {
  preencher(total);
  for (int i = 0; i < total; i++) c.maquinas[i].intervaloSegundos = (uint16_t)segundos;
  return validarConfig(c);
}
void cota_no_limite_exato_e_com_uma_a_mais() {
  const int casos[][2] = {{10, 1}, {20, 2}, {30, 3}, {45, 4}, {60, 6}, {90, 9}, {120, 12}, {300, 12}, {3600, 12}};
  for (int i = 0; i < 9; i++) {
    const int seg = casos[i][0], cabem = casos[i][1];
    TEST_ASSERT_EQUAL_INT(CFG_OK, comIntervalos(cabem, seg));
    if (cabem < 12) TEST_ASSERT_EQUAL_INT(CFG_COTA, comIntervalos(cabem + 1, seg));
  }
  preencher(12); c.total = 13;
  TEST_ASSERT_EQUAL_INT(CFG_TOTAL, validarConfig(c));
}
void cota_com_intervalos_misturados() {
  preencher(7);                                    // 1/2 + 6 x 1/12 = 1
  for (int i = 0; i < 7; i++) c.maquinas[i].intervaloSegundos = i == 0 ? 20 : 120;
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.maquinas[6].intervaloSegundos = 119;
  TEST_ASSERT_EQUAL_INT(CFG_COTA, validarConfig(c));
  comIntervalos(12, 120);                          // nenhuma pode baixar
  c.maquinas[3].intervaloSegundos = 60;
  TEST_ASSERT_EQUAL_INT(CFG_COTA, validarConfig(c));
  c.maquinas[3].intervaloSegundos = 119;
  TEST_ASSERT_EQUAL_INT(CFG_COTA, validarConfig(c));
}
// 1/3 + 1/3 + 1/3 e os vizinhos: em ponto flutuante a soma erra para os dois
// lados. Aqui o excesso e de menos de uma parte em um milhao.
void cota_nao_arredonda() {
  preencher(3);
  const uint16_t passa[3] = {15, 40, 120}, nao[3] = {15, 31, 930};   // 2/3+1/4+1/12 = 1
  for (int i = 0; i < 3; i++) c.maquinas[i].intervaloSegundos = passa[i];
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  for (int i = 0; i < 3; i++) c.maquinas[i].intervaloSegundos = nao[i];   // 2/3+10/31+1/93 = 1
  TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(c));
  c.maquinas[2].intervaloSegundos = 929;
  TEST_ASSERT_EQUAL_INT(CFG_COTA, validarConfig(c));
}
void ataque_intervalo_impossivel() {
  const uint16_t ruins[] = {0, 1, 9, 3601, 65535};   // 65535 = "-1" em 16 bits
  for (int i = 0; i < 5; i++) {
    preencher(1); c.maquinas[0].intervaloSegundos = ruins[i];
    TEST_ASSERT_EQUAL_INT(CFG_INTERVALO, validarConfig(c));
    const int n = montarConfig(b, sizeof(b), c, 1, 2);   // soma certa
    TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n));
  }
}
// O formato que esta na placa hoje, gravado pela fase 1.
void versao_1_e_lida_com_o_intervalo_padrao() {
  preencher(3);
  const int n = montarConfig(b, sizeof(b), c, 7, 9, 1);
  TEST_ASSERT_EQUAL_INT(16 + 110 + 3 * 31 + 4, n);
  TEST_ASSERT_EQUAL_INT(1, b[4]);
  Config lida;
  TEST_ASSERT_EQUAL_INT(CONFIG_BOA, ler(n, &lida));
  TEST_ASSERT_EQUAL_STRING(c.maquinas[2].nome, lida.maquinas[2].nome);
  TEST_ASSERT_EQUAL_UINT16(c.maquinas[2].bootSegundos, lida.maquinas[2].bootSegundos);
  for (int i = 0; i < 3; i++) TEST_ASSERT_EQUAL_UINT16(300, lida.maquinas[i].intervaloSegundos);
}

// ---- estragada por acidente ----
void qualquer_bit_trocado_e_percebido() {
  preencher(12);
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  for (int i = 0; i < n * 8; i++) {
    b[i / 8] ^= (uint8_t)(1 << (i % 8));
    TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n));
    b[i / 8] ^= (uint8_t)(1 << (i % 8));
  }
  TEST_ASSERT_EQUAL_INT(CONFIG_BOA, ler(n));
}
void qualquer_corte_e_percebido() {
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  for (int i = 1; i < n; i++) TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(i));
  TEST_ASSERT_EQUAL_INT(CONFIG_VAZIA, ler(0));
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(-1));
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n + 1));
}
void flash_apagada_ou_zerada_e_estragada() {
  memset(b, 0xFF, sizeof(b));
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(sizeof(b)));
  memset(b, 0, sizeof(b));
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(sizeof(b)));
}
void recusa_nao_mexe_no_destino() {
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  b[20] ^= 1;
  Config intacta, destino;
  memset(&intacta, 0x5A, sizeof(intacta));
  memcpy(&destino, &intacta, sizeof(destino));
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n, &destino));
  TEST_ASSERT_EQUAL_MEMORY(&intacta, &destino, sizeof(destino));
}
void versao_mais_nova_e_reconhecida() {
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  b[4] = CONFIG_VERSAO + 1;
  refazerSoma(n);
  TEST_ASSERT_EQUAL_INT(CONFIG_MAIS_NOVA, ler(n));
  b[4] = 0;
  refazerSoma(n);
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n));
}
void buffer_pequeno_nao_transborda() {
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  uint8_t* justo = (uint8_t*)malloc(n - 1);   // o sanitizador vigia as bordas
  TEST_ASSERT_EQUAL_INT(0, montarConfig(justo, n - 1, c, 1, 2));
  free(justo);
}

// ---- ataque: soma refeita ----
void ataque_quantidade_mentirosa() {
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  const uint8_t totais[] = {0, 2, 12, 13, 128, 255};
  for (int i = 0; i < 6; i++) {
    b[5] = totais[i];
    refazerSoma(n);
    TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n));
  }
}
void ataque_texto_sem_fim() {
  memset(c.ssid, 'A', sizeof(c.ssid));
  TEST_ASSERT_EQUAL_INT(CFG_SSID, validarConfig(c));
  preencher(1); memset(c.senha, 'a', sizeof(c.senha));
  TEST_ASSERT_EQUAL_INT(CFG_SENHA, validarConfig(c));
  preencher(1); memset(c.maquinas[0].nome, 'A', sizeof(c.maquinas[0].nome));
  TEST_ASSERT_EQUAL_INT(CFG_NOME, validarConfig(c));
  const int n = montarConfig(b, sizeof(b), c, 1, 2);
  TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, ler(n));
}
void ataque_treze_maquinas_na_memoria() {
  c.total = 13;
  TEST_ASSERT_EQUAL_INT(CFG_TOTAL, validarConfig(c));
  TEST_ASSERT_EQUAL_INT(0, montarConfig(b, sizeof(b), c, 1, 2));
  c.total = 0;
  TEST_ASSERT_EQUAL_INT(CFG_TOTAL, validarConfig(c));
}
// Aqui o tamanho e a soma combinam com a mentira. So o teto impede escrever
// a maquina 13 alem do fim do vetor.
void ataque_mais_maquinas_do_que_cabe_com_tamanho_coerente() {
  static uint8_t grande[CONFIG_CABECALHO + CONFIG_REDE + 255 * CONFIG_MAQUINA + 4];
  preencher(12);
  const int totais[] = {13, 14, 100, 255};
  for (int i = 0; i < 4; i++) {
    memset(grande, 'A', sizeof(grande));
    montarConfig(grande, sizeof(grande), c, 1, 2);
    const int n = bytesDaConfig(totais[i]);
    grande[5] = (uint8_t)totais[i];
    grande[6] = (uint8_t)n;
    grande[7] = (uint8_t)(n >> 8);
    escrever32(grande + n - 4, crc32(grande, n - 4));
    Config lida;
    uint32_t o, im;
    TEST_ASSERT_EQUAL_INT(CONFIG_ESTRAGADA, desmontarConfig(grande, n, lida, o, im));
  }
}
void ataque_blocos_aleatorios_com_soma_certa() {
  srand(42);
  for (int volta = 0; volta < 200000; volta++) {
    const int  total = 1 + rand() % 12;
    preencher(total);
    const int n = montarConfig(b, sizeof(b), c, 1, 2);
    const int trocas = 1 + rand() % 8;
    for (int k = 0; k < trocas; k++) b[4 + rand() % (n - 8)] = (uint8_t)rand();
    refazerSoma(n);
    Config lida;
    // O que passar tem que ser valido de verdade.
    if (ler(n, &lida) == CONFIG_BOA) TEST_ASSERT_EQUAL_INT(CFG_OK, validarConfig(lida));
  }
}
void ataque_lixo_puro() {
  srand(7);
  for (int volta = 0; volta < 100000; volta++) {
    const int n = rand() % (int)sizeof(b);
    uint8_t* justo = (uint8_t*)malloc(n ? n : 1);
    for (int i = 0; i < n; i++) justo[i] = (uint8_t)rand();
    Config lida;
    uint32_t o, im;
    TEST_ASSERT_NOT_EQUAL(CONFIG_BOA, desmontarConfig(justo, n, lida, o, im));
    free(justo);
  }
}
void todo_erro_tem_texto_que_cabe_no_historico() {
  for (int e = CFG_OK; e <= CFG_COTA; e++) {
    const char* t = textoErro((ErroConfig)e);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_TRUE(strlen(t) > 0 && strlen(t) <= 30);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(soma_confere_com_o_valor_conhecido);
  RUN_TEST(ida_e_volta_com_uma_e_com_doze);
  RUN_TEST(limites_que_valem);
  RUN_TEST(rede_invalida_e_recusada);
  RUN_TEST(endereco_impossivel_e_recusado);
  RUN_TEST(mac_impossivel_e_recusado);
  RUN_TEST(maquina_invalida_e_recusada);
  RUN_TEST(repetidos_sao_recusados);
  RUN_TEST(cota_no_limite_exato_e_com_uma_a_mais);
  RUN_TEST(cota_com_intervalos_misturados);
  RUN_TEST(cota_nao_arredonda);
  RUN_TEST(ataque_intervalo_impossivel);
  RUN_TEST(versao_1_e_lida_com_o_intervalo_padrao);
  RUN_TEST(qualquer_bit_trocado_e_percebido);
  RUN_TEST(qualquer_corte_e_percebido);
  RUN_TEST(flash_apagada_ou_zerada_e_estragada);
  RUN_TEST(recusa_nao_mexe_no_destino);
  RUN_TEST(versao_mais_nova_e_reconhecida);
  RUN_TEST(buffer_pequeno_nao_transborda);
  RUN_TEST(ataque_quantidade_mentirosa);
  RUN_TEST(ataque_texto_sem_fim);
  RUN_TEST(ataque_treze_maquinas_na_memoria);
  RUN_TEST(ataque_mais_maquinas_do_que_cabe_com_tamanho_coerente);
  RUN_TEST(ataque_blocos_aleatorios_com_soma_certa);
  RUN_TEST(ataque_lixo_puro);
  RUN_TEST(todo_erro_tem_texto_que_cabe_no_historico);
  return UNITY_END();
}
