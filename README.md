# ConnectX‑4 no Windows 10

Miniport Ethernet NDIS 6.84 experimental para a Mellanox ConnectX‑4, versão **0.1.9.0**. Validado num computador com Windows 10 Pro 22H2 x64 e nas duas funções PCIe com o ID `PCI\VEN_15B3&DEV_1013&SUBSYS_000815B3`.

## Resultados

| Interface | Velocidade negociada | Teste até ao servidor PUMA |
|---|---:|---:|
| Ethernet 2 | 100 Gb/s | 4/4 respostas ICMP |
| Ethernet 3 | 100 Gb/s | 4/4 respostas ICMP |

As duas portas arrancaram sem erros após um arranque a frio em Test Mode. A velocidade indicada é a da ligação física. O teste de ping confirma conectividade. A versão 0.1.9.0 entrega as seis páginas DMA iniciais do firmware em comandos `MANAGE_PAGES` individuais.

## Compilação

O [GitHub Actions](../../actions) compila o miniport a cada alteração na branch `main`, pull request ou tag de versão. Cada execução bem-sucedida disponibiliza o artefacto `connectx4-windows10-x64-unsigned` com os ficheiros SYS, INF, CAT e PDB, os respetivos SHA-256 e o commit de origem. O artefacto precisa de uma assinatura antes de poder ser instalado.

Para compilar localmente, usa PowerShell 7 e Visual Studio 2022 com as ferramentas C++ para x64.

```powershell
./scripts/build.ps1
```

O script descarrega as versões fixas `10.0.26100.6584` do SDK e do WDK da Microsoft a partir do NuGet e gera o pacote em `build/package`. Podes indicar instalações já extraídas com `-SdkRoot` e `-WdkRoot` e selecionar a versão do MSVC com `-MsvcRoot`. O Inf2Cat verifica o pacote para Windows 10 x64.

Antes de gerar o pacote, o script compila e executa quatro testes em modo de utilizador, com avisos do compilador tratados como erros. Cobrem a fila de comandos DMA, a negociação ISSI, a gestão de páginas do firmware e as filas e operações Ethernet. São verificações sem placa física. Os resultados das duas portas acima vêm do ensaio com a placa e com o pacote assinado para teste.

## Instalação em Test Mode

Estas instruções aplicam-se ao pacote que foi assinado localmente e usado para validar ambas as portas. É um ZIP separado do artefacto sem assinatura do GitHub Actions. O SHA-256 do ZIP de teste é `1D157785355B3BFB7666B6C06955479E0968EDFDC7B17743B5E3561BE7DB6BCF`.

Usa uma máquina de teste com Windows 10 22H2 x64. A configuração de Test Mode e a confiança no certificado afetam a máquina de teste. Se a política de segurança impedir o Test Mode, interrompe a instalação. [Documentação sobre Test Mode](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)

1. Confirma o ID PCI nas propriedades do dispositivo e verifica o SHA-256 do ZIP antes de o extrair. Guarda o trabalho antes de reiniciar.
2. Numa PowerShell aberta como administrador, ativa o Test Mode e reinicia.

   ```powershell
   bcdedit /set '{current}' testsigning on
   ```

3. Na pasta extraída, valida o certificado público e importa-o para as duas lojas de teste apenas se lhe quiseres atribuir confiança. [Documentação sobre certificados de teste](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/installing-a-test-certificate-on-a-test-computer)

   ```powershell
   $cert = Get-PfxCertificate .\ConnectX4-Test.cer
   if ($cert.Thumbprint -ne 'EF54E245DC43BDED2B8E473F0592C1468225542D') {
       throw 'O certificado de teste não corresponde ao pacote.'
   }
   Import-Certificate -FilePath .\ConnectX4-Test.cer -CertStoreLocation Cert:\LocalMachine\Root
   Import-Certificate -FilePath .\ConnectX4-Test.cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher
   Get-AuthenticodeSignature .\ConnectX4.sys, .\ConnectX4.cat
   ```

4. Confirma que as assinaturas aparecem como `Valid` e adiciona o driver. Se o Windows mantiver outro pacote por causa da ordem de preferência, seleciona o novo INF para cada função correspondente no Gestor de Dispositivos. [Instalação de drivers com assinatura de teste](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/installing-a-test-signed-driver-package-on-the-test-computer)

   ```powershell
   pnputil /add-driver .\ConnectX4.inf /install
   ```

5. Confirma que ambas as funções mostram a versão 0.1.9.0 sem erro. Para testar cada cabo, usa um IP de origem da interface correspondente e o IP do servidor nessa sub-rede.

### Voltar ao modo normal

Em PowerShell como administrador, executa o comando abaixo e reinicia. O driver com assinatura de teste deixa de carregar nesse arranque.

```powershell
bcdedit /set '{current}' testsigning off
```

Se adicionaste o certificado apenas para este ensaio, podes removê-lo das duas lojas de teste quando terminares.

## Referências

- [Mellanox Adapters Programmer’s Reference Manual](https://network.nvidia.com/sites/default/files/doc-2020/ethernet-adapters-programming-manual.pdf)
- [Implementação ConnectX do Snabb](https://github.com/snabbco/snabb/blob/master/src/apps/mellanox/connectx.lua)
- [Documentação sobre miniports NDIS](https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-miniport-drivers2)

## Licença

O código do driver está disponível sob a licença [Apache-2.0](LICENSE).
