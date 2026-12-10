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
- Tela de detalhes com associação da ROM selecionada.
- Núcleo Mupen64Plus-Next compilado para ARM64 e incluído no APK de debug.
- Frontend Vulkan/libretro nativo em C++ com negociação Vulkan do core.
- Tela experimental de jogo com SurfaceView, carregamento da ROM e controles virtuais básicos.

## Limitações atuais
- A integração Vulkan/ParaLLEl-RDP está em fase experimental e ainda precisa ser validada em aparelho físico.
- A sonda Vulkan é uma pré-verificação; a compatibilidade final depende da negociação do dispositivo, extensões e recursos exigidos pelo core.
- O áudio do core é encaminhado para o AudioTrack do Android; a latência e a estabilidade ainda precisam ser validadas em aparelho físico.
- Os controles virtuais cobrem direcional, A/B, quatro botões C independentes, Z, L/R e Start; mapeamento de controle físico ainda será completado.
- Alguns títulos exibidos são exemplos de interface e não representam ROMs instaladas.
- O sucesso da compilação não comprova que todos os jogos iniciem corretamente em todos os aparelhos.

## Abrir o projeto
1. Instale uma versão recente do Android Studio.
2. Instale o Android SDK Platform 37 pelo SDK Manager.
3. Abra a pasta raiz do projeto no Android Studio.
4. Aguarde a sincronização do Gradle.
5. Execute a configuração `app` em um emulador ou dispositivo Android.

É necessário usar JDK 17 ou a versão recomendada pelo Android Studio/Gradle.

## Compilação automática
O GitHub Actions instala os componentes do Android SDK, compila a variante debug e publica o APK como artefato quando a compilação termina com sucesso.


## Renderização ParaLLEl-RDP (experimental)

O M64plus compila o núcleo Mupen64Plus-Next para ARM64 com ParaLLEl-RDP habilitado e inclui o arquivo `libmupen64plus_next_libretro.so` no APK de debug. A ponte nativa usa a API Libretro e um frontend Vulkan Android para negociar a instância, o dispositivo e a apresentação da imagem. A tela experimental de jogo carrega a ROM selecionada pelo SAF, envia entradas básicas do controle virtual e encaminha amostras de áudio para o AudioTrack do Android.

A sonda JNI verifica Vulkan 1.1, recursos de armazenamento 8/16 bits e `VK_EXT_external_memory_host`; ela é apenas uma pré-verificação e não garante que o driver execute o renderizador corretamente. A extensão `VK_EXT_external_memory_host` melhora o caminho de memória: o código do ParaLLEl-RDP prevê fallback mais lento quando ela não está disponível, portanto sua ausência isolada não deve bloquear a tentativa de inicialização. O núcleo também é compilado com suporte GLES3 e inclui o plugin GLideN64, mas o frontend Android atual implementa somente a negociação/apresentação Vulkan. Portanto, GLideN64 ainda não é uma alternativa funcional: será necessário implementar um frontend OpenGL ES/EGL (criação do contexto, resolução de funções, ciclo de quadros e apresentação) antes de selecionar esse plugin. Não basta trocar a opção `mupen64plus-rdp-plugin`. Ainda faltam validação em aparelho físico, ajuste de latência de áudio e acabamento dos controles.

## Licenças

O núcleo Mupen64Plus-Next é GPL-2.0; o ParaLLEl-RDP, o frontend Vulkan de referência e o cabeçalho da API Libretro têm avisos MIT. Consulte `LICENSE`, `licenses/` e `THIRD_PARTY_NOTICES.md`. Distribuir o aplicativo com o core exige cumprir as obrigações da GPL-2.0, inclusive disponibilizar o código-fonte correspondente.
