# M64plus

Interface inicial de um aplicativo de biblioteca de jogos para Android, com identidade visual moderna e inspiração retrô.

## Tecnologias
- Kotlin
- Jetpack Compose
- Material 3
- Android 17 (API 37)

## Abrir o projeto
1. Instale uma versão recente do Android Studio.
2. Instale o Android SDK Platform 37 pelo SDK Manager.
3. Abra a pasta raiz do projeto no Android Studio.
4. Aguarde a sincronização do Gradle.
5. Execute a configuração `app` em um emulador ou dispositivo Android.

É necessário usar JDK 17 ou a versão de JDK recomendada pelo Android Studio/Gradle.

## Escopo desta etapa
Esta primeira versão contém somente a interface visual e navegação básica. Não inclui núcleo de emulação, leitura de ROMs ou integração com jogos.

## Compilação automática
O GitHub Actions instala o Android SDK Platform 37, compila a variante debug e publica o APK como artefato quando a compilação termina com sucesso.
