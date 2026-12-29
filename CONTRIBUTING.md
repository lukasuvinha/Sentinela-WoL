# Como contribuir

Obrigado pelo interesse no Sentinela. Este é um projeto pessoal, mantido
por uma pessoa só: as respostas podem demorar, e nem toda sugestão entra.

## Antes de escrever código

Abra uma issue contando o problema ou a ideia. Evita que você gaste tempo
em algo que não combina com o rumo do projeto.

## Nunca publique dados da sua rede

Vale para código, issue, commit, print e log:

- nunca envie o `src/secrets.h`, a pasta `.pio/` nem o firmware compilado:
  os três guardam a senha do Wi-Fi em texto claro;
- em exemplos, use IP `192.0.2.x`, MAC `AA:BB:CC:DD:EE:FF` e nomes
  genéricos de máquina e de rede.

## Fazendo a mudança

1. Faça um fork e crie uma branch a partir da `main`.
2. Copie o `src/secrets.example.h` para `src/secrets.h` e preencha.
3. Mude uma coisa por pull request.
4. Compile com `pio run`, sem avisos novos.
5. Se mudou uma mensagem ou um comportamento, atualize o README.
6. No pull request, conte o que mudou, por quê e como testou. Se não
   testou na placa, diga.

Convenções do código:

- comentários em português, sem acento, explicando o porquê;
- sem `String` nem alocação dinâmica no que roda o tempo todo;
- dados da instalação só no `src/secrets.h`.

## O acordo de contribuição (CLA)

Para uma contribuição entrar, você precisa aceitar o [CLA.md](CLA.md).
Leia o acordo e escreva este comentário no seu primeiro pull request:

> Li e aceito o CLA.md do Sentinela Wake-on-LAN, versão 1.0.

O aceite vale também para as suas próximas contribuições. Não coloque
endereço, documento nem outro dado pessoal no comentário.

### Por que ele existe

O projeto usa a GPL-3.0. Sem um acordo, mudar a licença no futuro exigiria
a autorização de cada pessoa que já contribuiu. Um caso previsto é uma
parte web que passe a rodar num servidor, que usaria a AGPL-3.0.

Em resumo (o que vale é o texto do acordo):

- o código que você escreveu continua sendo seu;
- você dá ao mantenedor uma permissão ampla e irrevogável de uso, que
  inclui publicar sob outras licenças, **até comerciais ou fechadas**;
- em troca, sua contribuição incluída no projeto também continua
  disponível sob a licença que ele usava quando você a enviou;
- o mantenedor decide o que entra e qual é o rumo do projeto.

Se você não concorda, tudo bem: a GPL-3.0 permite manter a sua própria
versão, e issues com ideias e defeitos continuam bem-vindas.

### Código de outras pessoas

Se parte do que você envia não é sua, diga no pull request de onde veio, de
quem é e qual é a licença, **antes** de o código ser aceito.
