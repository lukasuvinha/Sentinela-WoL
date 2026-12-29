#pragma once

// ---------------------------------------------------------------
// Formato da configuracao salva na placa
// ---------------------------------------------------------------
// Aqui mora O QUE se guarda e o que e aceito. De onde a configuracao vem e
// quando ela e gravada esta em configuracao_guarda.h.
//
// Sem Arduino.h, sem String e sem alocacao: roda igual no PC, onde os testes
// estragam cada bit de proposito (pio test -e native).
//
// O texto e montado byte a byte, e nao copiando a struct inteira. Copiar a
// struct levaria junto os buracos que o compilador deixa entre os campos, e
// uma troca de compilador mudaria o formato sem avisar.
//
//   posicao  tamanho  campo
//   0        4        marca "SNTL"
//   4        1        versao do formato
//   5        1        quantas maquinas
//   6        2        tamanho total, com a soma
//   8        4        ordem: a copia de ordem maior e a mais recente
//   12       4        impressao do secrets.h de onde ela veio
//   16       110      ssid, senha, IP, gateway, mascara
//   126      31 cada  nome, IP, MAC, tempo de boot
//   fim      4        soma de conferencia (CRC32) de tudo antes dela
//
// A marca, a versao e a soma no fim NAO podem mudar de lugar em versao
// nenhuma: e por elas que um firmware antigo reconhece uma configuracao mais
// nova que ele e deixa de apaga-la.

#include <stdint.h>
#include <string.h>

const int     MAQUINAS_MAX  = 12;
const uint8_t CONFIG_VERSAO = 1;

const int CONFIG_CABECALHO     = 16;
const int CONFIG_REDE          = 33 + 65 + 4 + 4 + 4;
const int CONFIG_MAQUINA       = 19 + 4 + 6 + 2;
const int CONFIG_BYTES_MAX     = CONFIG_CABECALHO + CONFIG_REDE + MAQUINAS_MAX * CONFIG_MAQUINA + 4;

struct Maquina {
  char     nome[19];       // 18 e o teto que cabe no historico
  uint8_t  ip[4];
  uint8_t  mac[6];         // da interface CABEADA da maquina
  uint16_t bootSegundos;
};

struct Config {
  char    ssid[33];
  char    senha[65];
  uint8_t ip[4];
  uint8_t gateway[4];
  uint8_t mascara[4];
  uint8_t total;
  Maquina maquinas[MAQUINAS_MAX];
};

enum ErroConfig {
  CFG_OK, CFG_SSID, CFG_SENHA, CFG_IP_PLACA, CFG_GATEWAY, CFG_MASCARA, CFG_TOTAL,
  CFG_NOME, CFG_IP_MAQUINA, CFG_MAC, CFG_BOOT, CFG_REPETIDA
};

enum LeituraConfig { CONFIG_VAZIA, CONFIG_BOA, CONFIG_ESTRAGADA, CONFIG_MAIS_NOVA };

inline const char* textoErro(ErroConfig e) {
  switch (e) {
    case CFG_OK:         return "sem erro";
    case CFG_SSID:       return "nome do Wi-Fi";
    case CFG_SENHA:      return "senha do Wi-Fi";
    case CFG_IP_PLACA:   return "IP do ESP32";
    case CFG_GATEWAY:    return "IP do roteador";
    case CFG_MASCARA:    return "mascara de rede";
    case CFG_TOTAL:      return "quantidade de maquinas";
    case CFG_NOME:       return "nome de maquina";
    case CFG_IP_MAQUINA: return "IP de maquina";
    case CFG_MAC:        return "MAC de maquina";
    case CFG_BOOT:       return "tempo de boot";
    case CFG_REPETIDA:   return "maquina repetida";
  }
  return "erro desconhecido";
}

// ---- Validacao ---------------------------------------------------------

// Tamanho do texto, ou -1 se ele nao termina dentro do campo.
inline int tamanhoTexto(const char* s, int campo) {
  const void* fim = memchr(s, '\0', campo);
  return fim ? (int)((const char*)fim - s) : -1;
}

inline bool ipDeAparelho(const uint8_t* ip) {
  return ip[0] != 0 && ip[0] != 127 && ip[0] < 224;
}

inline bool mascaraBoa(const uint8_t* m) {
  const uint32_t v = ((uint32_t)m[0] << 24) | ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
  // Invertida, uma mascara certa e 0..01..1; somando 1, sobra um bit so.
  const uint32_t resto = ~v;
  return v != 0 && resto >= 3 && (resto & (resto + 1)) == 0;
}

inline bool senhaBoa(const char* s) {
  const int n = tamanhoTexto(s, 65);
  if (n == 0) return true;                 // rede aberta
  if (n < 8) return false;                 // inclui o -1
  if (n < 64) return true;
  for (int i = 0; i < 64; i++) {           // 64 so vale como chave pronta
    const char x = s[i];
    if (!((x >= '0' && x <= '9') || (x >= 'a' && x <= 'f') || (x >= 'A' && x <= 'F'))) return false;
  }
  return true;
}

inline bool nomeBom(const char* s) {
  const int n = tamanhoTexto(s, 19);
  if (n <= 0) return false;
  for (int i = 0; i < n; i++) {
    if ((uint8_t)s[i] < 0x20 || s[i] == 0x7F) return false;
  }
  return true;
}

inline bool macBom(const uint8_t* m) {
  uint8_t soma = 0;
  for (int i = 0; i < 6; i++) soma |= m[i];
  return soma != 0 && (m[0] & 1) == 0;     // bit 0 ligado = grupo ou broadcast
}

inline ErroConfig validarConfig(const Config& c) {
  if (tamanhoTexto(c.ssid, sizeof(c.ssid)) <= 0) return CFG_SSID;
  if (!senhaBoa(c.senha)) return CFG_SENHA;
  if (!ipDeAparelho(c.ip)) return CFG_IP_PLACA;
  if (!ipDeAparelho(c.gateway)) return CFG_GATEWAY;
  if (!mascaraBoa(c.mascara)) return CFG_MASCARA;
  if (c.total < 1 || c.total > MAQUINAS_MAX) return CFG_TOTAL;
  for (int i = 0; i < c.total; i++) {
    const Maquina& m = c.maquinas[i];
    if (!nomeBom(m.nome)) return CFG_NOME;
    // O IP da propria placa responderia sempre, e a maquina de verdade
    // cairia sem ninguem perceber.
    if (!ipDeAparelho(m.ip) || memcmp(m.ip, c.ip, 4) == 0) return CFG_IP_MAQUINA;
    if (!macBom(m.mac)) return CFG_MAC;
    if (m.bootSegundos < 10 || m.bootSegundos > 600) return CFG_BOOT;
    for (int j = 0; j < i; j++) {
      const Maquina& o = c.maquinas[j];
      if (strcmp(m.nome, o.nome) == 0 || memcmp(m.ip, o.ip, 4) == 0 || memcmp(m.mac, o.mac, 6) == 0) {
        return CFG_REPETIDA;
      }
    }
  }
  return CFG_OK;
}

// ---- Montar e desmontar --------------------------------------------------

// CRC32 comum (o do zip). Pega acidente, nao ataque: quem escreve na flash
// refaz a soma. Por isso desmontarConfig() tambem valida cada campo.
inline uint32_t crc32(const uint8_t* dados, int n) {
  uint32_t soma = 0xFFFFFFFFu;
  for (int i = 0; i < n; i++) {
    soma ^= dados[i];
    for (int k = 0; k < 8; k++) soma = (soma >> 1) ^ (0xEDB88320u & (0u - (soma & 1u)));
  }
  return ~soma;
}

inline void escrever32(uint8_t* d, uint32_t v) {
  for (int i = 0; i < 4; i++) d[i] = (uint8_t)(v >> (8 * i));
}
inline uint32_t ler32(const uint8_t* o) {
  return (uint32_t)o[0] | ((uint32_t)o[1] << 8) | ((uint32_t)o[2] << 16) | ((uint32_t)o[3] << 24);
}

// Um campo atras do outro, na ida e na volta.
inline void por(uint8_t*& d, const void* o, int n) { memcpy(d, o, n); d += n; }
inline void tirar(const uint8_t*& o, void* d, int n) { memcpy(d, o, n); o += n; }

inline int bytesDaConfig(int total) {
  return CONFIG_CABECALHO + CONFIG_REDE + total * CONFIG_MAQUINA + 4;
}

// Devolve quantos bytes usou, ou 0 se nao couber.
inline int montarConfig(uint8_t* destino, int tamanho, const Config& c, uint32_t ordem, uint32_t impressao) {
  if (c.total < 1 || c.total > MAQUINAS_MAX) return 0;
  const int n = bytesDaConfig(c.total);
  if (n > tamanho) return 0;

  memcpy(destino, "SNTL", 4);
  destino[4] = CONFIG_VERSAO;
  destino[5] = c.total;
  destino[6] = (uint8_t)n;
  destino[7] = (uint8_t)(n >> 8);
  escrever32(destino + 8, ordem);
  escrever32(destino + 12, impressao);

  uint8_t* d = destino + CONFIG_CABECALHO;
  por(d, c.ssid, sizeof(c.ssid));
  por(d, c.senha, sizeof(c.senha));
  por(d, c.ip, 4);
  por(d, c.gateway, 4);
  por(d, c.mascara, 4);
  for (int i = 0; i < c.total; i++) {
    const Maquina& m = c.maquinas[i];
    por(d, m.nome, sizeof(m.nome));
    por(d, m.ip, 4);
    por(d, m.mac, 6);
    *d++ = (uint8_t)m.bootSegundos;
    *d++ = (uint8_t)(m.bootSegundos >> 8);
  }
  escrever32(d, crc32(destino, n - 4));
  return n;
}

// n e quantos bytes foram lidos: 0 = nada gravado, negativo = falha ao ler.
// So escreve em c, ordem e impressao se o resultado for CONFIG_BOA.
inline LeituraConfig desmontarConfig(const uint8_t* origem, int n, Config& c, uint32_t& ordem, uint32_t& impressao) {
  if (n == 0) return CONFIG_VAZIA;
  if (n < CONFIG_CABECALHO + 4 || memcmp(origem, "SNTL", 4) != 0) return CONFIG_ESTRAGADA;
  if (crc32(origem, n - 4) != ler32(origem + n - 4)) return CONFIG_ESTRAGADA;
  if (origem[4] > CONFIG_VERSAO) return CONFIG_MAIS_NOVA;
  if (origem[4] != CONFIG_VERSAO) return CONFIG_ESTRAGADA;

  const int total = origem[5];
  if (total < 1 || total > MAQUINAS_MAX) return CONFIG_ESTRAGADA;
  if (n != bytesDaConfig(total) || n != (origem[6] | (origem[7] << 8))) return CONFIG_ESTRAGADA;

  Config lida;
  memset(&lida, 0, sizeof(lida));
  const uint8_t* o = origem + CONFIG_CABECALHO;
  tirar(o, lida.ssid, sizeof(lida.ssid));
  tirar(o, lida.senha, sizeof(lida.senha));
  tirar(o, lida.ip, 4);
  tirar(o, lida.gateway, 4);
  tirar(o, lida.mascara, 4);
  lida.total = (uint8_t)total;
  for (int i = 0; i < total; i++) {
    Maquina& m = lida.maquinas[i];
    tirar(o, m.nome, sizeof(m.nome));
    tirar(o, m.ip, 4);
    tirar(o, m.mac, 6);
    m.bootSegundos = (uint16_t)(o[0] | (o[1] << 8));
    o += 2;
  }
  if (validarConfig(lida) != CFG_OK) return CONFIG_ESTRAGADA;

  c         = lida;
  ordem     = ler32(origem + 8);
  impressao = ler32(origem + 12);
  return CONFIG_BOA;
}
