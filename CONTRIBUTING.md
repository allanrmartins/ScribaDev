# Contribuindo com o ScribaDev

## Compilação e testes

O desktop e a CLI usam C++20, Qt 6 e CMake. Siga o [guia nativo](docs/desktop-nativo.md) para configurar o SDK e os testes de voz.

- No Windows, execute `./tools/native-windows.ps1` no Developer PowerShell x64.
- No macOS, execute `bash installer/macos/build-native.sh`.
- Inclua um teste para cada correção ou recurso. Use CTest e `QT_QPA_PLATFORM=offscreen` para testar a interface.
- Execute os testes com perfil temporário e dados sintéticos. Nunca use as gravações pessoais de quem está executando a suíte.
- A CI valida Windows x64, macOS Intel e Apple Silicon. Os testes de inferência baixam modelos em separado.

## Convenções de PR

- Commits no padrão `tipo(escopo): resumo` (ex.: `feat(timesheet): ...`, `fix(qt): ...`), mensagem em português.
- Um PR por assunto; PRs de épico podem ter vários commits organizados por marco.
- Para fechar issue automaticamente no merge, use `Closes #NN` no corpo do PR.
- Descreva como validou (suíte + teste manual quando envolver UI/áudio).

## Princípios do projeto

- **Local e privado**: áudio, transcrições e notas nunca saem da máquina do usuário; nenhuma telemetria.
- **Windows é a plataforma de referência**: mudanças multiplataforma não podem regredir o comportamento no Windows (o CI protege isso).
- **Qualidade acima de custo**: prefira a solução robusta e de manutenção simples; lint e testes quebrados se consertam ao ver.
