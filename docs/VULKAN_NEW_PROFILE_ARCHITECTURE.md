# Novo perfil Vulkan — plano de isolamento nativo

## Estado validado
- Branch de trabalho: `vulkan-new-profile`.
- Checkpoint funcional: `vulkan-new-profile-checkpoint-20261219`.
- Checkpoint criado a partir de `5337e5bbeb822e7002a09813b9cbef4564eb8416`.
- O seletor e os diretórios do novo perfil estão separados; o jogo inicia e executa.
- O renderer ainda usa o frontend Vulkan compartilhado.

## Auditoria do frontend atual
Arquivo: `app/src/main/cpp/libretro_vulkan.cpp`.

O frontend tem um único `VkFe g_fe` e uma única tabela de funções `VulkanFns g_fn`. O estado `VkFe` reúne:
- VkInstance, VkPhysicalDevice, VkDevice e filas de gráficos/apresentação;
- VkSurfaceKHR, VkSwapchainKHR, imagens e formato;
- command pool, command buffers, fences e semáforos por frame;
- índices de sincronização, imagem atual e semáforos/comandos recebidos do core;
- mutexes de fila, fence e estado;
- interface libretro Vulkan cujo `handle` aponta para a instância `VkFe`.

A tabela global `g_fn` também é compartilhada e contém os ponteiros Vulkan carregados dinamicamente. Portanto, duplicar apenas `VkFe` não é isolamento suficiente.

## Riscos que precisam ser preservados
1. O core cria/negocia o VkDevice e pode ser o dono da sua destruição. O frontend não pode destruir duas vezes o device.
2. O core entrega semáforos e command buffers; sua ordem e ownership precisam ser respeitados.
3. `wait_image_in_flight` espera a fence associada à imagem antes de reutilizar recursos.
4. O frontend faz transição de layout e transferência de ownership de queue family quando necessário.
5. A interface libretro expõe callbacks que usam `handle`; cada perfil deve apontar para seu próprio estado.
6. `shutdown_internal` precisa limpar apenas os recursos pertencentes à instância selecionada.

## Arquitetura proposta
- Criar uma instância de frontend por perfil: Vulkan legado e Vulkan novo.
- Cada instância possui sua própria `VulkanFns`, `VkFe`, configuração, estado de frame e sincronização.
- Toda função auxiliar que hoje lê `g_fe`/ `g_fn` deve receber uma referência explícita à instância, ou ser método de uma classe frontend.
- Os callbacks libretro recuperam a instância pelo `handle` recebido, nunca por variável global.
- A seleção do perfil acontece antes da negociação do contexto e permanece fixa até `nativeStop`.
- Inicialização com falha deve limpar somente a instância solicitada e permitir fallback controlado sem afetar outro perfil.

## Ordem de implementação
1. Introduzir um tipo/contexto explícito e injetar estado nos callbacks sem mudar a lógica de renderização.
2. Separar a tabela `VulkanFns` por instância, incluindo carregamento e liberação do loader.
3. Passar a instância explicitamente pelas rotinas de probe, init, swapchain, frame, present e shutdown.
4. Conectar o seletor Android/JNI ao identificador do frontend.
5. Compilar e testar o Vulkan legado, novo Vulkan e Glide64 separadamente.
6. Só depois medir fences, tempos de fila, apresentação e underruns de áudio. Não remover waits nem mudar present mode sem medições.

## Critério de aceitação
- O Vulkan legado continua abrindo os jogos e preserva saves/configuração.
- O novo Vulkan inicializa e encerra sem tocar no estado legado.
- Glide64 permanece inalterado.
- Logs identificam claramente o perfil e a instância.
- Não há destruição dupla, uso de handle inválido, travamento ou regressão de áudio.
