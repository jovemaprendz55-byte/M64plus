# Novo perfil Vulkan — estado da implementação e plano de isolamento

## Estado atual da branch
- Branch de trabalho: `vulkan-new-profile`.
- Checkpoint funcional preservado: `vulkan-new-profile-checkpoint-20261219`.
- O seletor Android diferencia Vulkan legado, Glide64 e Novo Vulkan.
- Os diretórios de sistema e saves do Novo Vulkan são separados.
- O identificador do perfil percorre Java → JNI → frontend nativo.
- O Build #442 compilou a primeira separação estrutural dos estados Vulkan.
- O commit seguinte (`652db464`) separa também o cache do loader e o estado do patch de driver por perfil; Build #443 está pendente no momento desta atualização.

## Separação já implementada em `libretro_vulkan.cpp`
- Existem dois estados: `g_fe_legacy` e `g_fe_new`.
- Existem duas tabelas de funções: `g_fn_legacy` e `g_fn_new`.
- A tabela de cada perfil contém seu próprio handle do loader, cache de driver e estado `bcnPatchAttempted`.
- Ponteiros ativos (`g_active_fe` e `g_active_fn`) e macros de compatibilidade (`g_fe` e `g_fn`) selecionam o perfil atual.
- Ao mudar de perfil, `set_profile` chama `shutdown_internal(false)` antes de alternar os ponteiros. A intenção é encerrar a sessão ativa usando sua própria tabela de funções.
- Apenas um frontend Vulkan fica ativo por vez. Isso não é suporte a duas sessões Vulkan simultâneas.

## O que ainda NÃO está isolado
- A implementação de probe, inicialização, swapchain, frame, apresentação e shutdown continua sendo uma implementação compartilhada que acessa o perfil selecionado por ponteiros globais.
- A interface libretro grava `handle = &fe`, mas os callbacks e rotinas auxiliares ainda precisam ser auditados para garantir que resolvam a instância recebida em vez de depender do perfil global ativo.
- Configurações de driver e preset continuam globais e compartilhadas intencionalmente.
- Os dois perfis ainda usam a mesma lógica de renderização/apresentação; não existe um renderer Vulkan novo independente.
- Compilação bem-sucedida não comprova alternância segura em runtime. É necessário testar início, parada, troca de perfil e reabertura de ROM.

## Regras de ownership e sincronização
1. O core pode criar e ser dono da destruição do `VkDevice`; não destruir duas vezes.
2. Semáforos e command buffers entregues pelo core devem manter ordem e ownership corretos.
3. A fence de uma imagem precisa ser concluída antes de reutilizar os recursos associados.
4. Transições de layout e transferência de ownership entre queue families precisam ser preservadas.
5. Callbacks libretro devem usar o `handle` da instância correta.
6. O shutdown só pode liberar recursos da sessão que está sendo encerrada.
7. Não remover waits, fences ou semáforos, nem trocar present mode, sem medições e prova de sincronização.

## Próximas etapas
1. Confirmar Build #443 para o cache de loader por perfil.
2. Auditar cada callback Vulkan e fazer o dispatch por `handle`, não por ponteiro global ativo.
3. Passar contexto explicitamente por probe, init, swapchain, frame, present e shutdown; eliminar macros globais quando seguro.
4. Só então criar implementação de renderização/apresentação realmente distinta para Novo Vulkan, sem alterar Glide64.
5. Testar Vulkan legado, Novo Vulkan e Glide64 separadamente no dispositivo Android 17.
6. Medir frame time, espera de fence, apresentação e underruns de áudio antes de qualquer otimização de latência.

## Critérios de aceitação
- Vulkan legado continua funcionando e preserva saves/configuração.
- Novo Vulkan inicia e encerra sem reutilizar handles ou funções de outro perfil.
- Alternar perfis e reabrir ROM não provoca travamento, tela preta ou destruição dupla.
- Glide64 permanece inalterado.
- Logs identificam perfil e instância.
- Ganhos de desempenho são demonstrados por métricas reproduzíveis, não presumidos pela separação estrutural.
