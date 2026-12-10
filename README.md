# M64plus

Aplicativo Android de biblioteca para jogos do Nintendo 64, com identidade visual moderna e inspiração retrô.

## Tecnologias
- Kotlin
- Jetpack Compose e Material 3
- Android 17 (API 37)
- Java 17

## Recursos implementados
- Tela inicial e navegação entre Início, Jogos, Favoritos e Ajustes.
- Biblioteca com títulos demonstrativos e ROMs encontradas no dispositivo.
- Pesquisa por nome e filtros por categoria.
- Favoritos salvos localmente.
- Seleção de pasta de ROMs pelo seletor de documentos do Android (SAF).
- Permissão persistente para a pasta selecionada e leitura automática da pasta salva ao abrir o app.
- Busca de arquivos `.z64`, `.n64` e `.v64`, incluindo subpastas (até 8 níveis e 5.000 entradas por varredura).
- Tela de detalhes com indicação quando uma ROM foi associada à ficha do jogo.

## Limitações atuais
- O projeto ainda não inclui um núcleo de emulação Nintendo 64.
- A associação da URI identifica o arquivo, mas ainda não carrega nem executa a ROM.
- O botão de iniciar jogo permanece desativado até a integração e validação do emulador.
- Alguns títulos exibidos são exemplos de interface e não representam ROMs instaladas.

## Abrir o projeto
1. Instale uma versão recente do Android Studio.
2. Instale o Android SDK Platform 37 pelo SDK Manager.
3. Abra a pasta raiz do projeto no Android Studio.
4. Aguarde a sincronização do Gradle.
5. Execute a configuração `app` em um emulador ou dispositivo Android.

É necessário usar JDK 17 ou a versão recomendada pelo Android Studio/Gradle.

## Compilação automática
O GitHub Actions instala os componentes do Android SDK, compila a variante debug e publica o APK como artefato quando a compilação termina com sucesso.


## Renderização ParaLLEl-RDP (em desenvolvimento)

O renderizador desejado para o M64plus é o ParaLLEl-RDP, integrado ao núcleo Mupen64Plus-Next por Vulkan. O ParaLLEl-RDP requer Vulkan 1.1, `VK_KHR_8bit_storage`, `VK_KHR_16bit_storage` e, para integração em emuladores, `VK_EXT_external_memory_host`. O app declara Vulkan 1.1 como recurso opcional e inclui uma pequena sonda JNI que verifica a versão da API, o suporte a armazenamento 8/16 bits e a extensão de memória externa. O resultado aparece nos ajustes. Essa sonda é apenas uma pré-verificação de compatibilidade: ela ainda não inicializa o ParaLLEl-RDP. A ponte frontend Vulkan/libretro e o teste real em aparelho ainda precisam ser implementados.
