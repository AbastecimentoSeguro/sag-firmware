#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <LittleFS.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <SPI.h>
#include <MFRC522.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>
#include <ArduinoOTA.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <esp_system.h>
#include <vector>
#include <algorithm>
#include "RTClib.h" 

const char* API_BASE_PADRAO = "https://sistema-sag-production.up.railway.app";
const char* PREFIXO_DISPOSITIVO_ID = "ESP32:";
const char* VERSAO_FIRMWARE = "1.8.12"; 

const char* CONFIG_AP_SSID = "SAG";
const char* CONFIG_AP_SENHA = "SAG12345";
const char* OTA_SENHA_PADRAO = "SAG12345";
const char* OTA_TOKEN_HTTP = ""; // Opcional: preencha se o repositorio GitHub for privado (Personal Access Token)
const char* GITHUB_OTA_MANIFEST_URL = "https://raw.githubusercontent.com/AbastecimentoSeguro/sag-firmware/refs/heads/main/version.json";
const byte DNS_PORT = 53;

const bool LIMPAR_MEMORIA_AO_TROCAR_FIRMWARE = false; 

const uint16_t PULSOS_POR_NUMERO_MOSTRADOR = 1;
const float LITROS_POR_NUMERO_MOSTRADOR = 0.1;

const uint8_t PINO_LCD_SDA = 21;
const uint8_t PINO_LCD_SCL = 22;

const uint8_t PINO_RFID_SS = 15;
const uint8_t PINO_RFID_SCK = 14;
const uint8_t PINO_RFID_MOSI = 13;
const uint8_t PINO_RFID_MISO = 12;
const uint8_t PINO_RFID_RST = 2;

const uint8_t PINO_FLUXO = 18;

// TECLADO: PINOS ORIGINAIS
const uint8_t PINOS_TECLADO_LINHAS[4] = {32, 33, 25, 19};
const uint8_t PINOS_TECLADO_COLUNAS[3] = {4, 34, 35};

const char MAPA_TECLADO[4][3] = {
  {'1', '2', '3'},
  {'4', '5', '6'},
  {'7', '8', '9'},
  {'*', '0', '#'}
};

// RELE DA BOMBA: movido para GPIO 5 (G5 - lado direito, possui pull-up interno no reset mantendo o rele desligado ao apertar RST)
const uint8_t PINO_RELE_BOMBA = 5;
const uint8_t RELE_ATIVO = LOW;

const unsigned long INTERVALO_RECONEXAO_WIFI_MS = 30000;
const unsigned long INTERVALO_FILA_MS = 15000;
const unsigned long INTERVALO_RECONSULTA_TAG_API_MS = 10000;
const uint16_t TEMPO_HTTP_TIMEOUT_MS = 15000;
const uint16_t TEMPO_LIMITE_CONSULTA_FRENTISTA_MS = 5000;  // Max 5s para sincronizar frentista antes de usar local
const uint16_t TEMPO_LIMITE_CONSULTA_KM_VEICULO_MS = 8000; // Max 8s para buscar KM do veiculo antes de usar local
const unsigned long INTERVALO_RETRY_OTA_FALHA_MS = 300000;
const unsigned long TIMEOUT_STALL_OTA_MS = 15000;

const unsigned long TEMPO_MOSTRAR_IDENTIFICADOR_SERIAL_MS = 60000;
const unsigned long INTERVALO_IDENTIFICADOR_SERIAL_MS = 3000;
const unsigned long INTERVALO_MIN_LOG_SERIAL_MS = 800;

// TIMEOUT DA BOMBA PARA 15 SEGUNDOS
const unsigned long TEMPO_SEM_FLUXO_FINALIZAR_MS = 15000; 

// TEMPO DA TELA DE BOAS-VINDAS (EM MILISSEGUNDOS: 500 = 0,5s | 1000 = 1s | 2000 = 2s)
const unsigned long TEMPO_BOAS_VINDAS_MS = 1000;

// TEMPO DE EXIBICAO DA PLACA AO PASSAR A TAG DO VEICULO
const unsigned long TEMPO_MOSTRAR_PLACA_MS = 1500;

// HEARTBEAT A CADA 1 MINUTO PARA MANTER ATIVO NO SITE E CHECAR OTA REMOTO
const unsigned long INTERVALO_HEARTBEAT_MS = 60000; 
unsigned long ultimoHeartbeatMs = 0;

const unsigned long TEMPO_MAX_TELA_SYNC_MS = 10000;
const unsigned long INTERVALO_LOG_FLUXO_MS = 1000;
const unsigned long INTERVALO_STATUS_SERIAL_MS = 5000;
const unsigned long INTERVALO_LCD_INTERNET_MS = 1000;
const unsigned long TEMPO_MOSTRAR_WIFI_CONECTADO_MS = 3000;
const int RSSI_WIFI_BAIXO_DBM = -75;

const size_t CAPACIDADE_JSON_TAGS = 32768;
const size_t CAPACIDADE_JSON_KMS = 16384;
const size_t MAX_ITENS_LOTE_FILA = 80;
const uint8_t MAX_TENTATIVAS_4XX_FILA = 3;

const char* ARQ_TAGS = "/tags_autorizadas.json";
const char* ARQ_FILA = "/fila_pendente.jsonl";
const char* ARQ_FILA_LEGADA = "/fila_pendente.json";
const char* ARQ_FILA_REJEITADA = "/fila_rejeitada.jsonl";
const char* ARQ_KMS = "/kms_veiculos.json";
const char* ARQ_BUILD = "/firmware_build.txt";
const char* BUILD_ID = __DATE__ " " __TIME__;

LiquidCrystal_I2C lcd(0x27, 16, 2);
MFRC522 rfid(PINO_RFID_SS, PINO_RFID_RST);
RTC_DS3231 rtc; 

Preferences prefs;
WebServer configServer(80);
DNSServer dnsServer;

const uint8_t LCD_CHAR_WIFI = 0;
const uint8_t LCD_CHAR_WIFI_FRACO = 1;
byte ICONE_WIFI[8] = { B00000, B01110, B10001, B00100, B01010, B00000, B00100, B00000 };
byte ICONE_WIFI_FRACO[8] = { B00000, B00000, B00000, B00100, B01010, B00000, B00100, B00000 };

enum Estado { CADASTRANDO_ADM, AGUARDANDO_SYNC, AGUARDANDO_FRENTISTA, AGUARDANDO_VEICULO, AGUARDANDO_KM, CONFIRMANDO_CANCELAMENTO, ABASTECENDO, PROCESSANDO_FINALIZACAO, AGUARDANDO_ADM_OTA };
enum TipoTag { TAG_NAO_ENCONTRADA, TAG_ADM, TAG_FRENTISTA, TAG_VEICULO };
enum ResultadoCheckOtaGithub { OTA_GITHUB_ATUALIZACAO_DISPONIVEL, OTA_GITHUB_JA_ATUALIZADO, OTA_GITHUB_ERRO };

struct ConfigDispositivo { bool configurado = false; String wifiSsid = ""; String wifiSenha = ""; String apiBaseUrl = ""; String dispositivoId = ""; };
struct ConsultaTag { TipoTag tipo = TAG_NAO_ENCONTRADA; String tag = ""; String nome = ""; String placa = ""; uint32_t kmAtual = 0; bool temKmAtual = false; };
struct SessaoAbastecimento { String frentistaTag = ""; String veiculoTag = ""; String veiculoPlaca = ""; uint32_t kmMinimoVeiculo = 0; bool temKmMinimoVeiculo = false; uint32_t kmRegistrado = 0; bool kmInformado = false; bool liberarSemKm = false; String dataHora = ""; bool ativa = false; };
struct ItemFilaPendente { String jsonLinha; String dataHora; uint32_t ordemOriginal; };
struct KmTagEnviado { String tagNorm; uint32_t km; };
struct RedeWifiPortal { String ssid; int32_t rssi; bool aberta; };

ConfigDispositivo config;
SessaoAbastecimento sessao;
Estado estado = AGUARDANDO_SYNC;

volatile uint32_t pulsosFluxo = 0;
volatile bool fluxoAtivo = false;
portMUX_TYPE muxFluxo = portMUX_INITIALIZER_UNLOCKED;

volatile unsigned long ultimoTempoPulso = 0;
const unsigned long TEMPO_DEBOUNCE_PULSO_US = 15000; 

String macEsp32 = "";
String kmDigitado = "";
String ultimoUidLido = "";
String ultimoUidConsultaApi = "";
String admLocalTag = "";

bool rtcEncontrado = false;
unsigned long ultimoUidMs = 0, ultimaConsultaTagApiMs = 0, ultimoWifiMs = 0, ultimoFilaMs = 0, ultimaTelaLitrosMs = 0, ultimoFluxoMs = 0, ultimoLogFluxoMs = 0, ultimoStatusSerialMs = 0, ultimaTelaInternetMs = 0, inicioIdentificadorSerialMs = 0, ultimoIdentificadorSerialMs = 0, inicioTelaSyncMs = 0;
uint32_t ultimoPulsoObservado = 0;
uint32_t totalPendenciasFilaCache = 0;
bool wifiEstavaConectado = false, portalWifiAtivo = false, pularTentativaWifiInicial = false, tecladoLiberado = true, telaCartaoNaoAutorizadoAtiva = false;
bool cancelamentoVeioDoAbastecimento = false;
bool syncPosReconexaoPendente = false;
bool ultimaSincronizacaoTeveErroRede = false;
bool sessaoInternetLenta = false;

// Estado OTA (atualizacao de firmware via Wi-Fi - acionada pela tecla 2 + cartao ADM)
bool otaEmAndamento = false;
bool arduinoOtaIniciado = false;
bool otaWebAutorizado = false;
bool otaWebTeveErro = false;
String otaWebErroMsg = "";
size_t otaWebBytesRecebidos = 0;
String ultimoErroOta = "";
String ultimaVersaoOtaFalha = "";
unsigned long ultimaTentativaOtaFalhaMs = 0;
bool otaRemotoPendente = false;
String otaRemotoUrlPendente = "";
String otaRemotoVersaoPendente = "";
String otaRemotoMd5Pendente = "";
bool reinicioRemotoPendente = false;
bool otaValidadoAposBoot = false;
String ultimoStatusGithubOta = "Aguardando tecla 2 + ADM";
unsigned long inicioAguardandoAdmOtaMs = 0;
const unsigned long TEMPO_TIMEOUT_ADM_OTA_MS = 25000;

char ultimaTeclaLida = '\0';
unsigned long inicioTelaCartaoNaoAutorizadoMs = 0;
const unsigned long TEMPO_TELA_CARTAO_NAO_AUTORIZADO_MS = 10000;
String uidCartaoNaoAutorizado = "";

void voltarParaInicio();
void mostrarTelaFluxoAtual();
void enviarHeartbeat();
void liberarFluxoAposTimeoutSync();
bool podeRodarInternetEmSegundoPlano();
bool podeRodarOtaAgora();
void iniciarModoConfiguracao();
void pararPortalWifiTemporariamente();
void iniciarArduinoOta();
void processarArduinoOta();
ResultadoCheckOtaGithub checarManifestoGithubOta(bool apenasSeForcar = false);
bool executarOtaRemotoUrl(const String& urlBruta, const String& versaoNova, const String& md5Esperado);
void processarOtaRemotoPendente();
void confirmarFirmwareOtaSeEstavel();
void processarTecladoAtalhoOta();
bool sincronizarBlocklist(uint16_t timeoutMs = 10000);
uint32_t contarPendenciasNaFila();
bool filaTemPendencias();
bool obterMaiorKmPendenteTag(const String& tag, uint32_t& kmMaior);
bool tagTemPendenciaNaFila(const String& tag);
void salvarKmLocalVeiculo(const String& tag, uint32_t kmAtual, bool forcarSobrescrita = true);
ConsultaTag consultarTagLocal(const String& uid, bool onlineNoSite = false, bool ignorarNomeEPlaca = false);
bool enviarRegistroAbastecimento(DynamicJsonDocument& registro, int* codigoHttpOut = nullptr, String* respostaOut = nullptr);
void sincronizarFilaPendentes(bool forcarAgora = false);
String formatarLitrosJsonLimpo(float litros);
void aguardarSincronizacaoNtpRapida(unsigned long timeoutMs = 1500);
String nomeEstadoAtual();

void mostrarLinha(uint8_t linha, String texto) {
  texto = texto.substring(0, 16);
  while (texto.length() < 16) texto += " ";
  lcd.setCursor(0, linha); lcd.print(texto);
}

unsigned long ultimoLogSerialMs = 0;

void imprimirSerialDevagar(const String& mensagem) {
  Serial.println(mensagem);
  ultimoLogSerialMs = millis();
}

void logEventoSerial(const String& mensagem) { (void)mensagem; }
#define logEvento(mensagem) logEventoSerial(String(mensagem))

void mostrarIdentificadorSerialPorUmMinuto() {
  if (macEsp32.length() == 0 && config.dispositivoId.length() == 0) return;
  if (inicioIdentificadorSerialMs == 0) {
    inicioIdentificadorSerialMs = millis();
    ultimoIdentificadorSerialMs = 0;
  }
  if (millis() - inicioIdentificadorSerialMs > TEMPO_MOSTRAR_IDENTIFICADOR_SERIAL_MS) return;
  if (ultimoIdentificadorSerialMs > 0 && millis() - ultimoIdentificadorSerialMs < INTERVALO_IDENTIFICADOR_SERIAL_MS) return;
  ultimoIdentificadorSerialMs = millis();

  String idAtual = config.dispositivoId.length() > 5 ? config.dispositivoId : String(PREFIXO_DISPOSITIVO_ID) + macEsp32;
  String ipAtual = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "OFFLINE";
  Serial.print("MAC: ");
  Serial.print(macEsp32);
  Serial.print(" | ID: ");
  Serial.print(idAtual);
  Serial.print(" | FW: ");
  Serial.print(VERSAO_FIRMWARE);
  Serial.print(" | IP: ");
  Serial.print(ipAtual);
  Serial.print(" | AP: ");
  Serial.print(WiFi.softAPIP().toString());
  Serial.print(" | FILA OFFLINE: ");
  Serial.println(totalPendenciasFilaCache);
  ultimoLogSerialMs = millis();
}

void imprimirWifiConectadoSerial() {
  if (WiFi.status() == WL_CONNECTED) {
    String ip = WiFi.localIP().toString();
    Serial.print("WIFI CONECTADO | SSID: ");
    Serial.print(WiFi.SSID());
    Serial.print(" | IP: ");
    Serial.print(ip);
    Serial.print(" | OTA WEB: http://");
    Serial.print(ip);
    Serial.print("/update | AP: ");
    Serial.println(WiFi.softAPIP().toString());
  } else {
    Serial.print("WIFI OFFLINE | AP: ");
    Serial.println(WiFi.softAPIP().toString());
  }
  ultimoLogSerialMs = millis();
}

void mostrarTela(String linha1, String linha2) {
  mostrarLinha(0, linha1); mostrarLinha(1, linha2);
  logEvento(String("LCD: ") + linha1 + " | " + linha2);
}

bool podeMostrarStatusInternetLcd() { return estado != ABASTECENDO && estado != PROCESSANDO_FINALIZACAO && !telaCartaoNaoAutorizadoAtiva; }

void atualizarStatusInternetLcd(bool forcar) {
  if (!podeMostrarStatusInternetLcd()) return;
  if (!forcar && millis() - ultimaTelaInternetMs < INTERVALO_LCD_INTERNET_MS) return;
  ultimaTelaInternetMs = millis();
  lcd.setCursor(15, 1);
  if (WiFi.status() == WL_CONNECTED) lcd.write(byte(WiFi.RSSI() <= RSSI_WIFI_BAIXO_DBM ? LCD_CHAR_WIFI_FRACO : LCD_CHAR_WIFI));
  else lcd.print(" ");
}

void atualizarMacEsp32() {
  WiFi.mode(WIFI_STA); 
  delay(150); 
  macEsp32 = WiFi.macAddress();
  macEsp32.toUpperCase();
}

String dispositivoIdPadraoAtual() {
  return String(PREFIXO_DISPOSITIVO_ID) + macEsp32;
}

String normalizarApiBase(String url) {
  url.trim(); while (url.endsWith("/")) url.remove(url.length() - 1);
  if (url.endsWith("/api")) url.remove(url.length() - 4);
  return url;
}

String montarEndpoint(const String& caminho) {
  String base = normalizarApiBase(config.apiBaseUrl);
  if (caminho.startsWith("/")) return base + caminho;
  return base + "/" + caminho;
}

String urlEncode(const String& valor) {
  String out = ""; const char* hex = "0123456789ABCDEF";
  for (size_t i = 0; i < valor.length(); i++) {
    char c = valor[i];
    bool livre = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
    if (livre) out += c; else { out += '%'; out += hex[(c >> 4) & 0x0F]; out += hex[c & 0x0F]; }
  } return out;
}

String normalizarTagRfid(String tag) {
  tag.trim(); tag.toUpperCase(); tag.replace(":", ""); tag.replace("-", ""); tag.replace(" ", ""); return tag;
}

void configurarNtp() { configTime(0, 0, "a.st1.ntp.br", "pool.ntp.org", "time.google.com"); }

String dataHoraUtcIso() {
  if (rtcEncontrado) {
    DateTime agoraRTC = rtc.now();
    bool rtcValido = agoraRTC.year() >= 2024 && agoraRTC.year() <= 2099 &&
                     agoraRTC.month() >= 1 && agoraRTC.month() <= 12 &&
                     agoraRTC.day() >= 1 && agoraRTC.day() <= 31 &&
                     agoraRTC.hour() < 24 && agoraRTC.minute() < 60 && agoraRTC.second() < 60;
    if (rtcValido) {
      char buffer[30];
      snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d.000Z", 
               agoraRTC.year(), agoraRTC.month(), agoraRTC.day(), 
               agoraRTC.hour(), agoraRTC.minute(), agoraRTC.second());
      return String(buffer);
    }
  }

  time_t agora = time(nullptr);
  if (agora < 1700000000) return ""; 
  struct tm info; gmtime_r(&agora, &info);
  char buffer[30]; strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S.000Z", &info);
  return String(buffer);
}

void sincronizarRtcComNtp() {
  if (!rtcEncontrado) return;
  time_t agora = time(nullptr);
  if (agora > 1700000000) { 
    rtc.adjust(DateTime(agora));
  }
}

void aguardarSincronizacaoNtpRapida(unsigned long timeoutMs) {
  unsigned long inicio = millis();
  while (time(nullptr) < 1700000000 && millis() - inicio < timeoutMs) {
    delay(100);
  }
  sincronizarRtcComNtp();
}

void salvarConfigNvs(const ConfigDispositivo& novaConfig) {
  prefs.begin("locpetro", false);
  prefs.putString("wifi_ssid", novaConfig.wifiSsid); prefs.putString("wifi_senha", novaConfig.wifiSenha);
  prefs.putString("api_url", normalizarApiBase(novaConfig.apiBaseUrl)); prefs.putString("dispositivo_id", novaConfig.dispositivoId);
  prefs.putBool("configurado", true); prefs.end();
}

bool carregarConfigNvs() {
  prefs.begin("locpetro", true);
  config.configurado = prefs.getBool("configurado", false);
  config.wifiSsid = prefs.getString("wifi_ssid", ""); config.wifiSenha = prefs.getString("wifi_senha", "");
  config.apiBaseUrl = normalizarApiBase(prefs.getString("api_url", "")); config.dispositivoId = prefs.getString("dispositivo_id", "");
  prefs.end();
  return config.configurado && config.wifiSsid.length() > 0 && config.apiBaseUrl.length() > 0 && config.dispositivoId.length() > 0;
}

void carregarAdmLocalNvs() { prefs.begin("locpetro", true); admLocalTag = prefs.getString("adm_tag", ""); prefs.end(); admLocalTag.trim(); admLocalTag.toUpperCase(); }
void salvarAdmLocalNvs(const String& uid) { admLocalTag = uid; admLocalTag.trim(); admLocalTag.toUpperCase(); prefs.begin("locpetro", false); prefs.putString("adm_tag", admLocalTag); prefs.end(); }
bool admLocalConfigurado() { return admLocalTag.length() > 0; }
bool ehCartaoAdmLocal(const String& uid) { return admLocalConfigurado() && normalizarTagRfid(uid) == normalizarTagRfid(admLocalTag); }

String paginaConfigHtml() {
  return R"rawliteral(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>SAG - Configurar Wi-Fi</title>
<style>
*{box-sizing:border-box}
body{margin:0;min-height:100vh;padding:24px 16px;background:#f5f7f6;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Arial,sans-serif;color:#1e293b;display:flex;align-items:flex-start;justify-content:center}
.card{width:100%;max-width:420px;margin-top:8px;background:#fff;border:2px solid #128238;border-radius:22px;padding:28px 24px 30px;box-shadow:0 10px 30px rgba(0,0,0,.08)}
.badge{display:inline-block;background:#dbf6e5;color:#0d7a34;font-size:12.5px;font-weight:800;letter-spacing:.3px;padding:7px 16px;border-radius:999px;margin-bottom:16px}
h1{margin:0 0 10px;font-size:27px;font-weight:800;color:#0b3317;line-height:1.15}
.sub{margin:0 0 22px;font-size:15px;line-height:1.45;color:#64707d}
.oculto{display:none!important}
.topo-lista{display:flex;align-items:center;justify-content:space-between;gap:10px;margin:0 0 12px}
.topo-lista span{font-size:14.5px;font-weight:700;color:#1e293b}
.btn-att{display:inline-flex;align-items:center;gap:6px;background:#e4f7eb;color:#0d7a34;border:1.5px solid #9ad9b0;border-radius:999px;padding:6px 13px;font-size:13.5px;font-weight:700;cursor:pointer;transition:background .15s ease}
.btn-att:hover,.btn-att:active{background:#d0f0dc}
.btn-att:disabled{opacity:.6;cursor:wait}
.lista{display:flex;flex-direction:column;gap:10px;max-height:290px;overflow-y:auto;padding-right:2px}
.rede{width:100%;display:flex;align-items:center;justify-content:space-between;gap:12px;padding:13px 14px;background:#fff;border:2px solid #cbd5e1;border-radius:13px;cursor:pointer;text-align:left;font-family:inherit;transition:border-color .15s ease,background .15s ease}
.rede:hover,.rede:active{border-color:#128238;background:#f3fbf6}
.rede-esq{display:flex;align-items:center;gap:11px;min-width:0;flex:1}
.rede-nome{font-size:15.5px;font-weight:600;color:#1e293b;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.rede-dir{display:flex;align-items:center;gap:8px;flex-shrink:0;color:#64748b;font-size:13.5px;font-weight:600}
.status-lista{padding:20px 14px;text-align:center;color:#64707d;font-size:14.5px;border:1.5px dashed #cbd5e1;border-radius:13px;background:#fafcfb}
.link-verde{display:inline-flex;align-items:center;gap:6px;margin-top:14px;padding:0;background:none;border:0;color:#128238;font-size:14.5px;font-weight:700;cursor:pointer;font-family:inherit}
.link-verde:hover{text-decoration:underline}
.voltar{margin:0 0 18px;font-size:14.5px}
.rede-sel{display:flex;align-items:center;justify-content:space-between;gap:12px;padding:14px 15px;margin-bottom:20px;background:#ecf9f0;border:2px solid #128238;border-radius:13px}
.rede-sel .rede-nome{font-weight:800;color:#0b3317}
.rede-sel .rede-dir{color:#128238}
.campo{margin-bottom:16px}
.lbl{display:block;margin:0 0 8px;font-size:14.5px;font-weight:700;color:#2d3748}
.inp{width:100%;padding:14px 16px;font-size:16px;color:#1e293b;background:#fff;border:2px solid #cbd5e1;border-radius:13px;outline:none;transition:border-color .15s ease}
.inp::placeholder{color:#7b8491}
.inp:focus{border-color:#128238}
.aviso-aberta{margin:0 0 20px;padding:12px 14px;border-radius:12px;background:#f3fbf6;border:1.5px solid #bfe6cc;color:#0d7a34;font-size:14px;font-weight:600}
.chk{display:flex;align-items:center;gap:10px;margin:12px 0 22px;font-size:15.5px;font-weight:600;color:#334155;cursor:pointer;user-select:none}
.chk input{width:19px;height:19px;margin:0;accent-color:#128238;cursor:pointer}
.btn{width:100%;padding:16px;background:#128238;color:#fff;border:0;border-radius:14px;font-size:16px;font-weight:800;letter-spacing:.4px;text-transform:uppercase;cursor:pointer;transition:background .15s ease}
.btn:hover,.btn:active{background:#0e6b2d}
.btn:disabled{opacity:.7;cursor:wait}
.rodape{margin:18px 0 0;text-align:center;font-size:13px;line-height:1.45;color:#6b7280}
.ico{width:20px;height:20px;flex-shrink:0;display:block}
.ico-sm{width:17px;height:17px;flex-shrink:0;display:block}
</style>
</head>
<body>
<main class="card">
  <div class="badge">SAG &bull; ABASTECIMENTO SEGURO</div>

  <section id="passoLista">
    <h1>Configurar Wi-Fi</h1>
    <p class="sub">Toque na rede 2.4 GHz que deseja conectar o SAG.</p>
    <div class="topo-lista">
      <span>Redes Wi-Fi (2.4 GHz)</span>
      <button type="button" class="btn-att" id="btnAtualizar" onclick="buscarRedes()">
        <svg class="ico-sm" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M21 12a9 9 0 1 1-2.64-6.36"/><polyline points="21 3 21 9 15 9"/></svg>
        <span id="txtAtualizar">Atualizar</span>
      </button>
    </div>
    <div id="listaRedes" class="lista">
      <div class="status-lista">Buscando redes Wi-Fi...</div>
    </div>
    <button type="button" class="link-verde" onclick="abrirManual()">Digitar rede manualmente</button>
  </section>

  <section id="passoConectar" class="oculto">
    <h1>Conectar ao Wi-Fi</h1>
    <button type="button" class="link-verde voltar" onclick="voltarParaLista()">&larr; Escolher outra rede</button>
    <form id="formWifi" method="POST" action="/salvar" onsubmit="aoEnviar()">
      <div id="redeSelecionadaBox" class="rede-sel oculto">
        <div class="rede-esq">
          <span id="selIconeWifi"></span>
          <span id="selNome" class="rede-nome"></span>
        </div>
        <div id="selDireita" class="rede-dir"></div>
      </div>

      <div id="blocoManual" class="campo oculto">
        <label class="lbl" for="ssidInput">Nome da Rede Wi-Fi (SSID)</label>
        <input class="inp" id="ssidInput" name="ssid" type="text" placeholder="Ex: Escritorio_2.4G" autocomplete="off" required>
      </div>

      <div id="avisoAberta" class="aviso-aberta oculto">Rede aberta &mdash; n&atilde;o exige senha.</div>

      <div id="blocoSenha">
        <div class="campo">
          <label class="lbl" for="senha">Senha do Wi-Fi</label>
          <input class="inp" id="senha" name="senha" type="password" placeholder="Digite a senha da rede" autocomplete="off">
        </div>
        <label class="chk" for="mostrar">
          <input type="checkbox" id="mostrar" onchange="alternarSenha()">
          <span>Mostrar senha</span>
        </label>
      </div>

      <button class="btn" id="btnConectar" type="submit">CONECTAR AO WI-FI</button>
    </form>
  </section>

  <p class="rodape">
    <a class="link-verde" style="margin-top:0;text-decoration:none" href="/update">Atualizar firmware via Wi-Fi (OTA)</a>
  </p>
</main>
<script>
function svgWifi(rssi, cor) {
  var c1 = cor;
  var c2 = rssi >= -75 ? cor : '#cbd5e1';
  var c3 = rssi >= -60 ? cor : '#cbd5e1';
  return '<svg class="ico" viewBox="0 0 24 24" fill="none" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">' +
    '<path d="M2 8.5a15.5 15.5 0 0 1 20 0" stroke="' + c3 + '"/>' +
    '<path d="M5.5 12.2a10.5 10.5 0 0 1 13 0" stroke="' + c2 + '"/>' +
    '<path d="M9 15.8a5.5 5.5 0 0 1 6 0" stroke="' + c1 + '"/>' +
    '<circle cx="12" cy="19.2" r="1.4" fill="' + c1 + '" stroke="none"/>' +
    '</svg>';
}
function svgCadeado(cor) {
  return '<svg class="ico-sm" viewBox="0 0 24 24" fill="' + cor + '"><path d="M17 10h-1V7a4 4 0 0 0-8 0v3H7a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2v-8a2 2 0 0 0-2-2zm-7-3a2 2 0 0 1 4 0v3h-4V7z"/></svg>';
}
function svgCheck() {
  return '<svg class="ico-sm" viewBox="0 0 24 24" fill="none" stroke="#128238" stroke-width="2.8" stroke-linecap="round" stroke-linejoin="round"><polyline points="20 6 9 17 4 12"/></svg>';
}
function alternarSenha() {
  var c = document.getElementById('mostrar');
  document.getElementById('senha').type = c.checked ? 'text' : 'password';
}
function resetarSenha() {
  var s = document.getElementById('senha');
  var c = document.getElementById('mostrar');
  s.value = '';
  s.type = 'password';
  c.checked = false;
}
function selecionarRede(rede) {
  resetarSenha();
  document.getElementById('passoLista').classList.add('oculto');
  document.getElementById('passoConectar').classList.remove('oculto');
  document.getElementById('blocoManual').classList.add('oculto');
  document.getElementById('redeSelecionadaBox').classList.remove('oculto');
  document.getElementById('ssidInput').value = rede.ssid;
  document.getElementById('selIconeWifi').innerHTML = svgWifi(rede.rssi, '#128238');
  document.getElementById('selNome').textContent = rede.ssid;
  var dir = document.getElementById('selDireita');
  if (rede.aberta) {
    dir.innerHTML = '<span>Aberta</span>' + svgCheck();
    document.getElementById('blocoSenha').classList.add('oculto');
    document.getElementById('avisoAberta').classList.remove('oculto');
  } else {
    dir.innerHTML = svgCadeado('#128238') + svgCheck();
    document.getElementById('avisoAberta').classList.add('oculto');
    document.getElementById('blocoSenha').classList.remove('oculto');
    var s = document.getElementById('senha');
    s.placeholder = 'Digite a senha da rede';
    setTimeout(function(){ s.focus(); }, 60);
  }
}
function abrirManual() {
  resetarSenha();
  document.getElementById('passoLista').classList.add('oculto');
  document.getElementById('passoConectar').classList.remove('oculto');
  document.getElementById('redeSelecionadaBox').classList.add('oculto');
  document.getElementById('avisoAberta').classList.add('oculto');
  document.getElementById('blocoManual').classList.remove('oculto');
  document.getElementById('blocoSenha').classList.remove('oculto');
  var inp = document.getElementById('ssidInput');
  inp.value = '';
  document.getElementById('senha').placeholder = 'Digite a senha (ou deixe vazio se aberta)';
  setTimeout(function(){ inp.focus(); }, 60);
}
function voltarParaLista() {
  resetarSenha();
  document.getElementById('passoConectar').classList.add('oculto');
  document.getElementById('passoLista').classList.remove('oculto');
  var btn = document.getElementById('btnConectar');
  btn.disabled = false;
  btn.textContent = 'CONECTAR AO WI-FI';
}
function aoEnviar() {
  var btn = document.getElementById('btnConectar');
  btn.disabled = true;
  btn.textContent = 'CONECTANDO...';
}
function renderizarRedes(redes, ocupado) {
  var box = document.getElementById('listaRedes');
  box.innerHTML = '';
  if (ocupado) {
    var d0 = document.createElement('div');
    d0.className = 'status-lista';
    d0.textContent = 'Abastecimento em andamento. Aguarde finalizar para buscar redes.';
    box.appendChild(d0);
    return;
  }
  if (!redes || !redes.length) {
    var d = document.createElement('div');
    d.className = 'status-lista';
    d.textContent = 'Nenhuma rede 2.4 GHz encontrada. Toque em Atualizar ou digite manualmente.';
    box.appendChild(d);
    return;
  }
  for (var i = 0; i < redes.length; i++) {
    (function(r){
      var b = document.createElement('button');
      b.type = 'button';
      b.className = 'rede';
      b.onclick = function(){ selecionarRede(r); };
      var esq = document.createElement('div');
      esq.className = 'rede-esq';
      esq.innerHTML = svgWifi(r.rssi, '#64748b');
      var nm = document.createElement('span');
      nm.className = 'rede-nome';
      nm.textContent = r.ssid;
      esq.appendChild(nm);
      var dir = document.createElement('div');
      dir.className = 'rede-dir';
      dir.innerHTML = r.aberta ? '<span>Aberta</span>' : svgCadeado('#64748b');
      b.appendChild(esq);
      b.appendChild(dir);
      box.appendChild(b);
    })(redes[i]);
  }
}
function buscarRedes() {
  var btn = document.getElementById('btnAtualizar');
  var txt = document.getElementById('txtAtualizar');
  var box = document.getElementById('listaRedes');
  btn.disabled = true;
  txt.textContent = 'Buscando...';
  box.innerHTML = '<div class="status-lista">Buscando redes Wi-Fi...</div>';
  var xhr = new XMLHttpRequest();
  xhr.open('GET', '/redes?t=' + Date.now(), true);
  xhr.timeout = 12000;
  xhr.onreadystatechange = function() {
    if (xhr.readyState !== 4) return;
    btn.disabled = false;
    txt.textContent = 'Atualizar';
    if (xhr.status === 200) {
      try {
        var dados = JSON.parse(xhr.responseText);
        if (dados && dados.ocupado) { renderizarRedes([], true); return; }
        renderizarRedes(Array.isArray(dados) ? dados : (dados.redes || []), false);
      } catch (e) {
        renderizarRedes([], false);
      }
    } else {
      box.innerHTML = '<div class="status-lista">N&atilde;o foi poss&iacute;vel buscar redes. Tente Atualizar ou digite manualmente.</div>';
    }
  };
  xhr.ontimeout = function() {
    btn.disabled = false;
    txt.textContent = 'Atualizar';
    box.innerHTML = '<div class="status-lista">Tempo esgotado na busca. Toque em Atualizar.</div>';
  };
  xhr.send();
}
buscarRedes();
</script>
</body>
</html>)rawliteral";
}

String paginaSalvoHtml() {
  return R"rawliteral(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>SAG - Conectando</title>
<style>
*{box-sizing:border-box}
body{margin:0;min-height:100vh;padding:24px 16px;background:#f5f7f6;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Arial,sans-serif;color:#1e293b;display:flex;align-items:flex-start;justify-content:center}
.card{width:100%;max-width:420px;margin-top:8px;background:#fff;border:2px solid #128238;border-radius:22px;padding:28px 24px 30px;box-shadow:0 10px 30px rgba(0,0,0,.08);text-align:center}
.badge{display:inline-block;background:#dbf6e5;color:#0d7a34;font-size:12.5px;font-weight:800;letter-spacing:.3px;padding:7px 16px;border-radius:999px;margin-bottom:16px}
h1{margin:0 0 10px;font-size:25px;font-weight:800;color:#0b3317}
.sub{margin:0;font-size:15px;line-height:1.45;color:#64707d}
</style>
</head>
<body>
<main class="card">
  <div class="badge">SAG &bull; ABASTECIMENTO SEGURO</div>
  <h1>Rede salva!</h1>
  <p class="sub">O SAG est&aacute; conectando ao Wi-Fi informado. Aguarde a confirma&ccedil;&atilde;o na tela do equipamento.</p>
</main>
</body>
</html>)rawliteral";
}

void iniciarConexaoWifiSta(const String& ssid, const String& senha) {
  if (senha.length() > 0) WiFi.begin(ssid.c_str(), senha.c_str());
  else WiFi.begin(ssid.c_str());
}

void enviarRedesWifiJson() {
  configServer.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate", true);
  if (estado == ABASTECENDO || estado == PROCESSANDO_FINALIZACAO) {
    configServer.send(200, "application/json; charset=utf-8", "{\"ocupado\":true,\"redes\":[]}");
    return;
  }

  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.scanDelete();
  int total = WiFi.scanNetworks(false, false);
  if (total < 0 && WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect(false);
    delay(120);
    total = WiFi.scanNetworks(false, false);
  }

  std::vector<RedeWifiPortal> redes;
  if (total > 0) {
    for (int i = 0; i < total; i++) {
      String ssid = WiFi.SSID(i);
      ssid.trim();
      if (ssid.length() == 0 || ssid == CONFIG_AP_SSID) continue;
      int32_t rssi = WiFi.RSSI(i);
      bool aberta = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);

      bool jaExiste = false;
      for (size_t j = 0; j < redes.size(); j++) {
        if (redes[j].ssid == ssid) {
          if (rssi > redes[j].rssi) {
            redes[j].rssi = rssi;
            redes[j].aberta = aberta;
          }
          jaExiste = true;
          break;
        }
      }
      if (!jaExiste) {
        RedeWifiPortal r;
        r.ssid = ssid;
        r.rssi = rssi;
        r.aberta = aberta;
        redes.push_back(r);
      }
    }
  }
  WiFi.scanDelete();

  std::sort(redes.begin(), redes.end(), [](const RedeWifiPortal& a, const RedeWifiPortal& b) {
    return a.rssi > b.rssi;
  });

  DynamicJsonDocument doc(4096);
  JsonArray arr = doc.to<JsonArray>();
  size_t limite = redes.size() > 20 ? 20 : redes.size();
  for (size_t i = 0; i < limite; i++) {
    JsonObject obj = arr.createNestedObject();
    obj["ssid"] = redes[i].ssid;
    obj["rssi"] = redes[i].rssi;
    obj["aberta"] = redes[i].aberta;
  }

  String jsonOut;
  serializeJson(arr, jsonOut);
  configServer.send(200, "application/json; charset=utf-8", jsonOut);
}

bool conectarWifiPortal(const String& ssid, const String& senha) {
  String ssidLimpo = ssid; ssidLimpo.trim(); if (ssidLimpo.length() == 0) return false;
  WiFi.mode(WIFI_AP_STA); WiFi.setSleep(false); WiFi.disconnect(false); delay(600);
  iniciarConexaoWifiSta(ssidLimpo, senha);
  mostrarTela("Conectando", "WiFi..."); unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000) { delay(300); dnsServer.processNextRequest(); configServer.handleClient(); }
  bool conectado = WiFi.status() == WL_CONNECTED;
  if (conectado) { String ssidConectado = WiFi.SSID(); ssidConectado.trim(); conectado = ssidConectado == ssidLimpo; if (!conectado) { WiFi.disconnect(false); delay(300); } }
  return conectado;
}

void mostrarIpWifiConectadoRapido() {
  imprimirWifiConectadoSerial();
  mostrarTela("WiFi conectado", WiFi.localIP().toString());
  unsigned long inicio = millis();
  while (millis() - inicio < TEMPO_MOSTRAR_WIFI_CONECTADO_MS) { dnsServer.processNextRequest(); configServer.handleClient(); delay(100); }
}

void desligarBomba();

String nomeEstadoAtual() {
  switch (estado) {
    case CADASTRANDO_ADM: return "CADASTRANDO_ADM";
    case AGUARDANDO_SYNC: return "AGUARDANDO_SYNC";
    case AGUARDANDO_FRENTISTA: return "AGUARDANDO_FRENTISTA";
    case AGUARDANDO_VEICULO: return "AGUARDANDO_VEICULO";
    case AGUARDANDO_KM: return "AGUARDANDO_KM";
    case CONFIRMANDO_CANCELAMENTO: return "CONFIRMANDO_CANCELAMENTO";
    case ABASTECENDO: return "ABASTECENDO";
    case PROCESSANDO_FINALIZACAO: return "PROCESSANDO_FINALIZACAO";
    case AGUARDANDO_ADM_OTA: return "AGUARDANDO_ADM_OTA";
  }
  return "DESCONHECIDO";
}

bool podeRodarOtaAgora() {
  if (otaEmAndamento) return false;
  return estado == AGUARDANDO_FRENTISTA || estado == AGUARDANDO_SYNC || estado == CADASTRANDO_ADM || estado == AGUARDANDO_ADM_OTA;
}

String paginaUpdateHtml() {
  return R"rawliteral(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>SAG - Atualizar Firmware (OTA)</title>
<style>
*{box-sizing:border-box}
body{margin:0;min-height:100vh;padding:24px 16px;background:#f5f7f6;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Arial,sans-serif;color:#1e293b;display:flex;align-items:flex-start;justify-content:center}
.card{width:100%;max-width:440px;margin-top:8px;background:#fff;border:2px solid #128238;border-radius:22px;padding:26px 22px 28px;box-shadow:0 10px 30px rgba(0,0,0,.08)}
.badge{display:inline-block;background:#dbf6e5;color:#0d7a34;font-size:12.5px;font-weight:800;letter-spacing:.3px;padding:7px 16px;border-radius:999px;margin-bottom:14px}
h1{margin:0 0 8px;font-size:24px;font-weight:800;color:#0b3317;line-height:1.15}
.sub{margin:0 0 18px;font-size:14.5px;line-height:1.45;color:#64707d}
.info{background:#f8faf9;border:1.5px solid #d7e4dc;border-radius:13px;padding:12px 14px;margin-bottom:18px;font-size:13.5px;line-height:1.6;color:#334155}
.info b{color:#0b3317}
.campo{margin-bottom:14px}
.lbl{display:block;margin:0 0 7px;font-size:14px;font-weight:700;color:#2d3748}
.inp{width:100%;padding:12px 14px;font-size:15px;color:#1e293b;background:#fff;border:2px solid #cbd5e1;border-radius:12px;outline:none}
.inp:focus{border-color:#128238}
.btn{width:100%;padding:15px;background:#128238;color:#fff;border:0;border-radius:14px;font-size:15.5px;font-weight:800;letter-spacing:.4px;text-transform:uppercase;cursor:pointer}
.btn:disabled{opacity:.65;cursor:wait}
.prog-wrap{display:none;margin-top:16px}
.prog-bar-bg{width:100%;height:14px;background:#e2e8f0;border-radius:999px;overflow:hidden}
.prog-bar{width:0%;height:100%;background:#128238;transition:width .15s ease}
.msg{margin-top:12px;font-size:14px;font-weight:700;text-align:center;min-height:20px}
.ok{color:#0d7a34}.err{color:#b91c1c}
.rodape{margin:16px 0 0;text-align:center;font-size:13.5px}
.rodape a{color:#128238;font-weight:700;text-decoration:none}
</style>
</head>
<body>
<main class="card">
  <div class="badge">SAG &bull; ATUALIZA&Ccedil;&Atilde;O WI-FI (OTA)</div>
  <h1>Atualizar Firmware</h1>
  <p class="sub">Na Arduino IDE use <b>Sketch &rarr; Exportar bin&aacute;rio compilado</b> e selecione o arquivo <b>.bin</b> abaixo.</p>
  <div id="infoBox" class="info">Carregando status do SAG...</div>
  <form id="formOta" onsubmit="enviarOta(event)">
    <div class="campo">
      <label class="lbl" for="senhaOta">Senha OTA</label>
      <input class="inp" id="senhaOta" type="password" placeholder="Digite a senha OTA" required>
    </div>
    <div class="campo">
      <label class="lbl" for="arquivoBin">Arquivo de firmware (.bin)</label>
      <input class="inp" id="arquivoBin" type="file" accept=".bin" required>
    </div>
    <button class="btn" id="btnEnviar" type="submit">ENVIAR E ATUALIZAR</button>
  </form>
  <button class="btn" id="btnGithub" type="button" onclick="checarGithub()" style="margin-top:10px;background:#0f5132">VERIFICAR ATUALIZA&Ccedil;&Atilde;O NO GITHUB AGORA</button>
  <div class="prog-wrap" id="progWrap">
    <div class="prog-bar-bg"><div class="prog-bar" id="progBar"></div></div>
  </div>
  <div id="msgBox" class="msg"></div>
  <p class="rodape"><a href="/">&larr; Voltar para configurar Wi-Fi</a></p>
</main>
<script>
function carregarStatus() {
  var xhr = new XMLHttpRequest();
  xhr.open('GET', '/status?t=' + Date.now(), true);
  xhr.onreadystatechange = function() {
    if (xhr.readyState !== 4 || xhr.status !== 200) return;
    try {
      var s = JSON.parse(xhr.responseText);
      document.getElementById('infoBox').innerHTML =
        '<b>ID:</b> ' + s.dispositivoId + '<br>' +
        '<b>Firmware atual:</b> v' + s.versaoFirmware + '<br>' +
        '<b>Wi-Fi:</b> ' + (s.wifiConectado ? (s.wifiSsid + ' (' + s.wifiRssi + ' dBm)') : 'Offline') + '<br>' +
        '<b>IP:</b> ' + s.ipLocal + ' &bull; <b>Rel&eacute;:</b> GPIO ' + s.pinoRele + '<br>' +
        '<b>Estado:</b> ' + s.estado + ' &bull; <b>Fila offline:</b> ' + s.pendenciasFila + '<br>' +
        '<b>GitHub OTA:</b> ' + (s.githubOtaStatus || '-');
    } catch (e) {}
  };
  xhr.send();
}
function checarGithub() {
  var senha = document.getElementById('senhaOta').value;
  var msg = document.getElementById('msgBox');
  var btn = document.getElementById('btnGithub');
  if (!senha) { msg.className = 'msg err'; msg.textContent = 'Digite a senha OTA acima primeiro.'; return; }
  btn.disabled = true;
  btn.textContent = 'VERIFICANDO GITHUB...';
  msg.className = 'msg';
  msg.textContent = 'Consultando version.json no GitHub...';
  var xhr = new XMLHttpRequest();
  xhr.open('POST', '/check-github-ota?senha=' + encodeURIComponent(senha), true);
  xhr.onreadystatechange = function() {
    if (xhr.readyState !== 4) return;
    btn.disabled = false;
    btn.textContent = 'VERIFICAR ATUALIZACAO NO GITHUB AGORA';
    try {
      var resp = JSON.parse(xhr.responseText);
      msg.className = resp.ok ? 'msg ok' : 'msg err';
      msg.textContent = resp.mensagem || 'Verificacao concluida.';
    } catch (e) {
      msg.className = 'msg err';
      msg.textContent = xhr.responseText || 'Erro ao verificar GitHub.';
    }
    carregarStatus();
  };
  xhr.send();
}
function enviarOta(ev) {
  ev.preventDefault();
  var arq = document.getElementById('arquivoBin').files[0];
  var senha = document.getElementById('senhaOta').value;
  var msg = document.getElementById('msgBox');
  var btn = document.getElementById('btnEnviar');
  var wrap = document.getElementById('progWrap');
  var bar = document.getElementById('progBar');
  if (!arq) { msg.className = 'msg err'; msg.textContent = 'Selecione um arquivo .bin.'; return; }
  btn.disabled = true;
  btn.textContent = 'ENVIANDO...';
  wrap.style.display = 'block';
  bar.style.width = '0%';
  msg.className = 'msg';
  msg.textContent = 'Enviando firmware... Nao desligue o SAG.';
  var fd = new FormData();
  fd.append('firmware', arq, arq.name);
  var xhr = new XMLHttpRequest();
  xhr.open('POST', '/update?senha=' + encodeURIComponent(senha), true);
  xhr.upload.onprogress = function(e) {
    if (e.lengthComputable) {
      var pct = Math.round((e.loaded / e.total) * 100);
      bar.style.width = pct + '%';
      msg.textContent = 'Gravando firmware: ' + pct + '%';
    }
  };
  xhr.onreadystatechange = function() {
    if (xhr.readyState !== 4) return;
    btn.disabled = false;
    btn.textContent = 'ENVIAR E ATUALIZAR';
    var texto = 'Erro na atualizacao.';
    var ok = false;
    try {
      var resp = JSON.parse(xhr.responseText);
      ok = !!resp.ok;
      texto = resp.mensagem || texto;
    } catch (e) {
      ok = xhr.status === 200;
      texto = xhr.responseText || texto;
    }
    msg.className = ok ? 'msg ok' : 'msg err';
    msg.textContent = texto;
    if (ok) bar.style.width = '100%';
  };
  xhr.onerror = function() {
    btn.disabled = false;
    btn.textContent = 'ENVIAR E ATUALIZAR';
    msg.className = 'msg err';
    msg.textContent = 'Falha de conexao durante o envio.';
  };
  xhr.send(fd);
}
carregarStatus();
</script>
</body>
</html>)rawliteral";
}

void enviarStatusJson() {
  configServer.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate", true);
  DynamicJsonDocument doc(768);
  doc["dispositivoId"] = config.dispositivoId.length() ? config.dispositivoId : dispositivoIdPadraoAtual();
  doc["versaoFirmware"] = VERSAO_FIRMWARE;
  doc["wifiConectado"] = (WiFi.status() == WL_CONNECTED);
  doc["wifiSsid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : "";
  doc["wifiRssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  doc["ipLocal"] = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  doc["heapLivre"] = ESP.getFreeHeap();
  doc["uptimeSeg"] = (uint32_t)(millis() / 1000UL);
  doc["pendenciasFila"] = totalPendenciasFilaCache;
  doc["estado"] = nomeEstadoAtual();
  doc["pinoRele"] = PINO_RELE_BOMBA;
  doc["otaDisponivel"] = podeRodarOtaAgora();
  doc["githubOtaStatus"] = ultimoStatusGithubOta;
  doc["ultimoErroOta"] = ultimoErroOta;
  String jsonOut;
  serializeJson(doc, jsonOut);
  configServer.send(200, "application/json; charset=utf-8", jsonOut);
}

void processarUploadOtaWeb() {
  HTTPUpload& upload = configServer.upload();
  if (upload.status == UPLOAD_FILE_START) {
    otaWebAutorizado = false;
    otaWebTeveErro = false;
    otaWebErroMsg = "";
    otaWebBytesRecebidos = 0;

    String senhaInformada = configServer.arg("senha");
    if (senhaInformada != OTA_SENHA_PADRAO) {
      otaWebTeveErro = true;
      otaWebErroMsg = "Senha OTA invalida.";
      return;
    }
    if (!podeRodarOtaAgora()) {
      otaWebTeveErro = true;
      otaWebErroMsg = "Abastecimento ou operacao em andamento. Aguarde finalizar.";
      return;
    }

    fluxoAtivo = false;
    desligarBomba();
    otaEmAndamento = true;
    otaWebAutorizado = true;
    mostrarTela("OTA WiFi...", "Nao desligue");
    imprimirSerialDevagar("OTA WEB INICIADO: " + upload.filename);

    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      otaWebTeveErro = true;
      otaWebErroMsg = String("Falha ao iniciar flash: ") + Update.errorString();
      ultimoErroOta = otaWebErroMsg;
      otaEmAndamento = false;
      otaWebAutorizado = false;
      imprimirSerialDevagar("ERRO OTA WEB: " + otaWebErroMsg);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!otaWebAutorizado || otaWebTeveErro) return;
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      otaWebTeveErro = true;
      otaWebErroMsg = String("Erro gravando flash: ") + Update.errorString();
      ultimoErroOta = otaWebErroMsg;
      Update.abort();
      otaEmAndamento = false;
      imprimirSerialDevagar("ERRO OTA WEB WRITE: " + otaWebErroMsg);
    } else {
      otaWebBytesRecebidos += upload.currentSize;
      static unsigned long ultimoLcdOtaMs = 0;
      if (millis() - ultimoLcdOtaMs >= 400) {
        ultimoLcdOtaMs = millis();
        mostrarLinha(1, String(otaWebBytesRecebidos / 1024) + " KB gravados");
      }
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!otaWebAutorizado || otaWebTeveErro) return;
    if (Update.end(true)) {
      imprimirSerialDevagar("OTA WEB CONCLUIDO (" + String(upload.totalSize) + " bytes). Reiniciando...");
      mostrarTela("OTA Concluido!", "Reiniciando...");
    } else {
      otaWebTeveErro = true;
      otaWebErroMsg = String("Falha ao finalizar OTA: ") + Update.errorString();
      ultimoErroOta = otaWebErroMsg;
      otaEmAndamento = false;
      imprimirSerialDevagar("ERRO OTA WEB END: " + otaWebErroMsg);
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (otaWebAutorizado) {
      Update.abort();
    }
    otaWebTeveErro = true;
    otaWebErroMsg = "Upload OTA cancelado ou interrompido.";
    ultimoErroOta = otaWebErroMsg;
    otaEmAndamento = false;
    otaWebAutorizado = false;
    voltarParaInicio();
  }
}

void finalizarUploadOtaWeb() {
  configServer.sendHeader("Connection", "close");
  if (!otaWebTeveErro && otaWebAutorizado && !Update.hasError()) {
    configServer.send(200, "application/json; charset=utf-8", "{\"ok\":true,\"mensagem\":\"Firmware atualizado com sucesso! Reiniciando o SAG...\"}");
    delay(1000);
    ESP.restart();
  } else {
    String msg = otaWebErroMsg.length() ? otaWebErroMsg : "Falha na atualizacao OTA.";
    DynamicJsonDocument doc(256);
    doc["ok"] = false;
    doc["mensagem"] = msg;
    String jsonOut;
    serializeJson(doc, jsonOut);
    configServer.send(400, "application/json; charset=utf-8", jsonOut);
    otaEmAndamento = false;
    otaWebAutorizado = false;
    mostrarTelaFluxoAtual();
  }
}

void enviarPortal() { configServer.send(200, "text/html; charset=utf-8", paginaConfigHtml()); }
void redirecionarPortal() { configServer.sendHeader("Location", String("http://") + WiFi.softAPIP().toString(), true); configServer.send(302, "text/plain", ""); }

void pararPortalWifiTemporariamente() {
  if (!portalWifiAtivo) return;
  dnsServer.stop();
  configServer.stop();
  WiFi.softAPdisconnect(true);
  portalWifiAtivo = false;
}

void iniciarModoConfiguracao() {
  if (portalWifiAtivo) return;
  if (config.apiBaseUrl.length() == 0) config.apiBaseUrl = normalizarApiBase(API_BASE_PADRAO);
  if (config.dispositivoId.length() == 0) config.dispositivoId = dispositivoIdPadraoAtual();
  
  WiFi.mode(WIFI_AP_STA); WiFi.softAP(CONFIG_AP_SSID, CONFIG_AP_SENHA); dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  mostrarTela("Rede LocPetro", CONFIG_AP_SENHA);

  static bool rotasPortalRegistradas = false;
  if (!rotasPortalRegistradas) {
    rotasPortalRegistradas = true;
    configServer.on("/", HTTP_GET, []() { enviarPortal(); });
    configServer.on("/redes", HTTP_GET, []() { enviarRedesWifiJson(); });
    configServer.on("/status", HTTP_GET, []() { enviarStatusJson(); });
    configServer.on("/update", HTTP_GET, []() {
      configServer.send(200, "text/html; charset=utf-8", paginaUpdateHtml());
    });
    configServer.on("/update", HTTP_POST, finalizarUploadOtaWeb, processarUploadOtaWeb);
    configServer.on("/check-github-ota", HTTP_POST, []() {
      if (configServer.arg("senha") != OTA_SENHA_PADRAO) {
        configServer.send(403, "application/json; charset=utf-8", "{\"ok\":false,\"mensagem\":\"Senha OTA invalida.\"}");
        return;
      }
      if (!podeRodarOtaAgora()) {
        configServer.send(409, "application/json; charset=utf-8", "{\"ok\":false,\"mensagem\":\"SAG ocupado em abastecimento. Tente apos finalizar.\"}");
        return;
      }
      if (WiFi.status() != WL_CONNECTED) {
        configServer.send(503, "application/json; charset=utf-8", "{\"ok\":false,\"mensagem\":\"SAG sem Wi-Fi conectado.\"}");
        return;
      }
      bool agendou = (checarManifestoGithubOta() == OTA_GITHUB_ATUALIZACAO_DISPONIVEL);
      DynamicJsonDocument doc(256);
      doc["ok"] = true;
      doc["agendado"] = agendou;
      doc["mensagem"] = agendou ? ("Nova versao encontrada (" + otaRemotoVersaoPendente + "). Iniciando atualizacao...") : ultimoStatusGithubOta;
      String out;
      serializeJson(doc, out);
      configServer.send(200, "application/json; charset=utf-8", out);
    });
    configServer.on("/salvar", HTTP_POST, []() {
      if (estado == ABASTECENDO || estado == PROCESSANDO_FINALIZACAO || otaEmAndamento) {
        configServer.send(409, "text/plain; charset=utf-8", "SAG ocupado em abastecimento ou atualizacao. Tente novamente apos finalizar.");
        return;
      }
      ConfigDispositivo nova; nova.configurado = true; nova.wifiSsid = configServer.arg("ssid"); nova.wifiSsid.trim(); nova.wifiSenha = configServer.arg("senha");
      nova.apiBaseUrl = normalizarApiBase(API_BASE_PADRAO); nova.dispositivoId = config.dispositivoId.length() ? config.dispositivoId : dispositivoIdPadraoAtual();
      config = nova; salvarConfigNvs(nova); pularTentativaWifiInicial = false; ultimoFilaMs = 0;
      configServer.send(200, "text/html; charset=utf-8", paginaSalvoHtml());
      if (conectarWifiPortal(nova.wifiSsid, nova.wifiSenha)) {
        wifiEstavaConectado = true;
        syncPosReconexaoPendente = false;
        configurarNtp();
        aguardarSincronizacaoNtpRapida(1500);
        iniciarArduinoOta();
        mostrarIpWifiConectadoRapido();
        if (filaTemPendencias()) {
          mostrarTela("Sincronizando", "enviando fila...");
          sincronizarFilaPendentes(true);
        }
        sincronizarBlocklist();
        enviarHeartbeat();
        ultimoHeartbeatMs = millis();
        voltarParaInicio();
      }
      else { WiFi.disconnect(false); wifiEstavaConectado = false; mostrarTela("Nao conectou", "modo offline"); delay(1800); }
    });
    configServer.onNotFound([]() { if (configServer.method() == HTTP_GET) enviarPortal(); else redirecionarPortal(); });
  }
  configServer.begin(); portalWifiAtivo = true;
}

void processarPortalWifi() { if (!portalWifiAtivo) return; dnsServer.processNextRequest(); configServer.handleClient(); }

void limparMemoriaQuandoFirmwareMudar() {
  if (!LIMPAR_MEMORIA_AO_TROCAR_FIRMWARE) return;
  String buildSalvo = "";
  if (LittleFS.exists(ARQ_BUILD)) { File arquivo = LittleFS.open(ARQ_BUILD, "r"); if (arquivo) { buildSalvo = arquivo.readString(); buildSalvo.trim(); arquivo.close(); } }
  if (buildSalvo == BUILD_ID) return;
  mostrarTela("Limpando", "memoria ESP"); delay(1000);
  prefs.begin("locpetro", false); prefs.clear(); prefs.end(); LittleFS.format(); LittleFS.begin(true);
  File arquivo = LittleFS.open(ARQ_BUILD, "w"); if (arquivo) { arquivo.print(BUILD_ID); arquivo.close(); }
}

void IRAM_ATTR isrSensorFluxo() { 
  if (!fluxoAtivo) return; 
  unsigned long tempoAtual = micros();
  
  if (tempoAtual - ultimoTempoPulso < TEMPO_DEBOUNCE_PULSO_US) {
      return; 
  }
  
  ultimoTempoPulso = tempoAtual;

  portENTER_CRITICAL_ISR(&muxFluxo); 
  pulsosFluxo++; 
  portEXIT_CRITICAL_ISR(&muxFluxo); 
}

void zerarPulsos() { 
  portENTER_CRITICAL(&muxFluxo); 
  pulsosFluxo = 0; 
  portEXIT_CRITICAL(&muxFluxo); 
}

uint32_t obterPulsos() { uint32_t pulsos; portENTER_CRITICAL(&muxFluxo); pulsos = pulsosFluxo; portEXIT_CRITICAL(&muxFluxo); return pulsos; }
uint32_t obterNumeroMostrador() { uint16_t divisor = PULSOS_POR_NUMERO_MOSTRADOR; if (divisor == 0) divisor = 1; return obterPulsos() / divisor; }
String formatarNumeroMostrador(uint32_t valor) { return String(valor / 10) + "," + String(valor % 10); }
String formatarMostradorAtual() { return formatarNumeroMostrador(obterNumeroMostrador()); }
float obterLitros() { return obterNumeroMostrador() * LITROS_POR_NUMERO_MOSTRADOR; }

String formatarLitrosJsonLimpo(float litros) {
  if (litros < 0.0f) litros = 0.0f;
  uint32_t ml = (uint32_t)(litros * 1000.0f + 0.5f);
  char buf[24];
  snprintf(buf, sizeof(buf), "%lu.%03lu", (unsigned long)(ml / 1000UL), (unsigned long)(ml % 1000UL));
  String s(buf);
  while (s.length() > 3 && s.endsWith("0") && s[s.length() - 2] != '.') {
    s.remove(s.length() - 1);
  }
  return s;
}

void ligarBomba() { digitalWrite(PINO_RELE_BOMBA, RELE_ATIVO); }
void desligarBomba() { digitalWrite(PINO_RELE_BOMBA, !RELE_ATIVO); rfid.PCD_Init(); }
void verificarSaudeRfid() {
  static unsigned long ultimoCheckRfidMs = 0;
  if (estado == ABASTECENDO || estado == PROCESSANDO_FINALIZACAO) return;
  if (millis() - ultimoCheckRfidMs < 3000) return;
  ultimoCheckRfidMs = millis();
  byte ver = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  if (ver == 0x00 || ver == 0xFF) {
    SPI.begin(PINO_RFID_SCK, PINO_RFID_MISO, PINO_RFID_MOSI, PINO_RFID_SS);
    rfid.PCD_Init();
  }
}
void processarStatusSerial() {}

void iniciarWifi() {
  if (WiFi.status() == WL_CONNECTED) { wifiEstavaConectado = true; configurarNtp(); aguardarSincronizacaoNtpRapida(1500); iniciarArduinoOta(); imprimirWifiConectadoSerial(); return; }
  if (pularTentativaWifiInicial || config.wifiSsid.length() == 0) { wifiEstavaConectado = false; imprimirWifiConectadoSerial(); mostrarTela("Modo offline", "sem WiFi"); delay(1000); return; }
  mostrarTela("Conectando", "WiFi..."); 
  WiFi.mode(WIFI_AP_STA); WiFi.setSleep(false); iniciarConexaoWifiSta(config.wifiSsid, config.wifiSenha);
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 15000) delay(300);
  if (WiFi.status() == WL_CONNECTED) { wifiEstavaConectado = true; configurarNtp(); aguardarSincronizacaoNtpRapida(1500); iniciarArduinoOta(); mostrarIpWifiConectadoRapido(); } 
  else { wifiEstavaConectado = false; imprimirWifiConectadoSerial(); mostrarTela("Modo offline", "sem WiFi"); delay(1000); }
}

void manterWifi() {
  if (otaEmAndamento) return;
  if (config.wifiSsid.length() == 0 || pularTentativaWifiInicial) return;
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiEstavaConectado) {
      wifiEstavaConectado = true;
      configurarNtp();
      iniciarArduinoOta();
      imprimirWifiConectadoSerial();
      ultimoFilaMs = 0;
      if (podeRodarInternetEmSegundoPlano()) {
        syncPosReconexaoPendente = false;
        mostrarTela("WiFi voltou", "sincronizando");
        aguardarSincronizacaoNtpRapida(1500);
        if (filaTemPendencias()) {
          sincronizarFilaPendentes(true);
        }
        sincronizarBlocklist();
        enviarHeartbeat();
        ultimoHeartbeatMs = millis();
        mostrarTelaFluxoAtual();
      } else {
        syncPosReconexaoPendente = true;
      }
    } else if (syncPosReconexaoPendente && podeRodarInternetEmSegundoPlano()) {
      syncPosReconexaoPendente = false;
      mostrarTela("WiFi voltou", "sincronizando");
      aguardarSincronizacaoNtpRapida(1500);
      if (filaTemPendencias()) {
        sincronizarFilaPendentes(true);
      }
      sincronizarBlocklist();
      enviarHeartbeat();
      ultimoHeartbeatMs = millis();
      mostrarTelaFluxoAtual();
    }
    return;
  }
  wifiEstavaConectado = false;
  if (millis() - ultimoWifiMs < INTERVALO_RECONEXAO_WIFI_MS) return;
  ultimoWifiMs = millis(); WiFi.disconnect(false); WiFi.setSleep(false); iniciarConexaoWifiSta(config.wifiSsid, config.wifiSenha);
}

bool iniciarHttp(HTTPClient& http, WiFiClientSecure& client, const String& url) {
  http.setTimeout(TEMPO_HTTP_TIMEOUT_MS);
  if (url.startsWith("https://")) { client.setInsecure(); return http.begin(client, url); }
  return http.begin(url);
}

bool httpPostJson(const String& url, const String& body, int& codigo, String& resposta) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure client; HTTPClient http; if (!iniciarHttp(http, client, url)) return false;
  http.addHeader("Content-Type", "application/json");
  codigo = http.POST(body); resposta = http.getString(); http.end(); return codigo >= 200 && codigo < 300;
}

void analisarRespostaHeartbeatParaOta(const String& resposta) {
  String r = resposta;
  r.trim();
  if (!r.startsWith("{")) return;

  DynamicJsonDocument respDoc(1024);
  if (deserializeJson(respDoc, r)) return;

  bool pedirReinicio = respDoc["reiniciar"] | false;
  if (pedirReinicio) {
    reinicioRemotoPendente = true;
  }

  String otaUrl = "";
  String otaVersao = "";
  String otaMd5 = "";
  bool otaForcar = false;

  if (respDoc["ota"].is<JsonObject>()) {
    JsonObject otaObj = respDoc["ota"].as<JsonObject>();
    const char* u1 = otaObj["url"] | "";
    const char* v1 = otaObj["versao"] | "";
    const char* v2 = otaObj["version"] | "";
    const char* m1 = otaObj["md5"] | "";
    bool f1 = otaObj["forcar"] | false;
    bool f2 = otaObj["force"] | false;
    otaUrl = String(u1);
    otaVersao = (strlen(v1) > 0) ? String(v1) : String(v2);
    otaMd5 = String(m1);
    otaForcar = f1 || f2;
  } else {
    const char* u1 = respDoc["otaUrl"] | "";
    const char* u2 = respDoc["firmwareUrl"] | "";
    const char* v1 = respDoc["otaVersao"] | "";
    const char* v2 = respDoc["firmwareVersao"] | "";
    const char* m1 = respDoc["otaMd5"] | "";
    const char* m2 = respDoc["firmwareMd5"] | "";
    bool f1 = respDoc["otaForcar"] | false;
    otaUrl = (strlen(u1) > 0) ? String(u1) : String(u2);
    otaVersao = (strlen(v1) > 0) ? String(v1) : String(v2);
    otaMd5 = (strlen(m1) > 0) ? String(m1) : String(m2);
    otaForcar = f1;
  }

  otaUrl.trim();
  otaVersao.trim();
  otaMd5.trim();
  otaMd5.toLowerCase();

  if (otaUrl.length() == 0) return;

  bool precisaAtualizar = otaForcar || (otaVersao.length() > 0 && otaVersao != VERSAO_FIRMWARE);
  if (!precisaAtualizar) return;

  if (!otaForcar && ultimaVersaoOtaFalha.length() > 0 && ultimaVersaoOtaFalha == otaVersao &&
      millis() - ultimaTentativaOtaFalhaMs < INTERVALO_RETRY_OTA_FALHA_MS) {
    return;
  }

  otaRemotoUrlPendente = otaUrl;
  otaRemotoVersaoPendente = otaVersao;
  otaRemotoMd5Pendente = otaMd5;
  otaRemotoPendente = true;
  imprimirSerialDevagar("OTA REMOTO AGENDADO: v" + (otaVersao.length() ? otaVersao : String("nova")) + " -> " + otaUrl);
}

void enviarHeartbeat() {
  if (WiFi.status() != WL_CONNECTED || otaEmAndamento) return;
  sincronizarRtcComNtp();
  DynamicJsonDocument doc(768);
  doc["dispositivoId"] = config.dispositivoId;
  doc["versaoFirmware"] = VERSAO_FIRMWARE;
  doc["wifiSsid"] = WiFi.SSID();
  doc["wifiRssi"] = WiFi.RSSI();
  doc["ipLocal"] = WiFi.localIP().toString();
  doc["heapLivre"] = ESP.getFreeHeap();
  doc["uptimeSeg"] = (uint32_t)(millis() / 1000UL);
  doc["pendenciasFila"] = totalPendenciasFilaCache;
  doc["estado"] = nomeEstadoAtual();
  doc["pinoRele"] = PINO_RELE_BOMBA;
  doc["otaSuportado"] = true;
  if (ultimoErroOta.length() > 0) doc["ultimoErroOta"] = ultimoErroOta;
  String body; serializeJson(doc, body);
  int codigo = 0; String resposta = "";
  if (httpPostJson(montarEndpoint("/api/iot/heartbeat"), body, codigo, resposta)) {
    imprimirSerialDevagar(String("HEARTBEAT OK (Firmware ") + VERSAO_FIRMWARE + " | IP: " + WiFi.localIP().toString() + ")");
  } else {
    imprimirSerialDevagar(String("FALHA HEARTBEAT HTTP=") + String(codigo) + " RESP=" + resposta);
  }
}

void verificarHeartbeat() {
  if (otaEmAndamento) return;
  if (estado != AGUARDANDO_FRENTISTA && estado != AGUARDANDO_SYNC) return;
  if (millis() - ultimoHeartbeatMs >= INTERVALO_HEARTBEAT_MS) { ultimoHeartbeatMs = millis(); enviarHeartbeat(); }
}

void confirmarFirmwareOtaSeEstavel() {
  if (otaValidadoAposBoot) return;
  esp_err_t res = esp_ota_mark_app_valid_cancel_rollback();
  otaValidadoAposBoot = true;
  if (res == ESP_OK) {
    imprimirSerialDevagar("OTA ROLLBACK: Firmware v" + String(VERSAO_FIRMWARE) + " validado com sucesso.");
  }
}

void iniciarArduinoOta() {
  if (arduinoOtaIniciado || WiFi.status() != WL_CONNECTED) return;

  String sufixo = macEsp32;
  sufixo.replace(":", "");
  if (sufixo.length() > 4) sufixo = sufixo.substring(sufixo.length() - 4);
  String host = "SAG-" + (sufixo.length() ? sufixo : String("IOT"));

  ArduinoOTA.setHostname(host.c_str());
  ArduinoOTA.setPassword(OTA_SENHA_PADRAO);

  ArduinoOTA.onStart([]() {
    fluxoAtivo = false;
    desligarBomba();
    otaEmAndamento = true;
    String tipo = (ArduinoOTA.getCommand() == U_FLASH) ? "Firmware" : "LittleFS";
    imprimirSerialDevagar("ARDUINO OTA INICIADO (" + tipo + ")");
    mostrarTela("OTA WiFi (IDE)", "Nao desligue");
  });

  ArduinoOTA.onProgress([](unsigned int progresso, unsigned int total) {
    if (total == 0) return;
    static int ultimoPct = -1;
    int pct = (int)((progresso * 100UL) / total);
    if (pct != ultimoPct && (pct % 5 == 0 || pct == 100)) {
      ultimoPct = pct;
      mostrarLinha(1, "Gravando " + String(pct) + "%");
    }
  });

  ArduinoOTA.onEnd([]() {
    imprimirSerialDevagar("ARDUINO OTA CONCLUIDO! Reiniciando...");
    mostrarTela("OTA Concluido!", "Reiniciando...");
  });

  ArduinoOTA.onError([](ota_error_t erro) {
    String msg = "Erro OTA IDE: ";
    if (erro == OTA_AUTH_ERROR) msg += "Auth";
    else if (erro == OTA_BEGIN_ERROR) msg += "Begin";
    else if (erro == OTA_CONNECT_ERROR) msg += "Connect";
    else if (erro == OTA_RECEIVE_ERROR) msg += "Receive";
    else if (erro == OTA_END_ERROR) msg += "End";
    else msg += String((int)erro);
    ultimoErroOta = msg;
    otaEmAndamento = false;
    imprimirSerialDevagar(msg);
    mostrarTela("Erro OTA IDE", "Voltando...");
    delay(1500);
    voltarParaInicio();
  });

  ArduinoOTA.begin();
  arduinoOtaIniciado = true;
  imprimirSerialDevagar("ArduinoOTA ativo em " + host + ".local (" + WiFi.localIP().toString() + ")");
}

void processarArduinoOta() {
  if (!arduinoOtaIniciado || WiFi.status() != WL_CONNECTED) return;
  if (!otaEmAndamento && !podeRodarOtaAgora()) return;
  ArduinoOTA.handle();
}

String montarAssinaturaOta(const String& versao, const String& md5) {
  String v = versao; v.trim();
  String m = md5; m.trim(); m.toLowerCase();
  return v + "|" + m;
}

String obterUltimaAssinaturaOtaForcadaNvs() {
  prefs.begin("locpetro", true);
  String sig = prefs.getString("ota_forcada_sig", "");
  prefs.end();
  sig.trim();
  return sig;
}

void salvarUltimaAssinaturaOtaForcadaNvs(const String& versao, const String& md5) {
  String sig = montarAssinaturaOta(versao, md5);
  prefs.begin("locpetro", false);
  prefs.putString("ota_forcada_sig", sig);
  prefs.end();
}

bool executarOtaRemotoUrl(const String& urlBruta, const String& versaoNova, const String& md5Esperado) {
  if (WiFi.status() != WL_CONNECTED || !podeRodarOtaAgora()) return false;

  // Antes de atualizar, garante envio de todos os abastecimentos pendentes da fila offline
  if (filaTemPendencias()) {
    mostrarTela("OTA aguardando", "enviando fila");
    sincronizarFilaPendentes(true);
    if (filaTemPendencias()) {
      ultimoErroOta = "OTA adiado: fila offline ainda tem pendencias";
      imprimirSerialDevagar(ultimoErroOta);
      mostrarTelaFluxoAtual();
      return false;
    }
  }

  String urlFinal = urlBruta;
  urlFinal.trim();
  if (!urlFinal.startsWith("http://") && !urlFinal.startsWith("https://")) {
    urlFinal = montarEndpoint(urlFinal);
  }

  fluxoAtivo = false;
  desligarBomba();
  otaEmAndamento = true;
  ultimoErroOta = "";

  mostrarTela("OTA Remoto", versaoNova.length() ? ("v" + versaoNova) : "Baixando...");
  imprimirSerialDevagar("INICIANDO OTA REMOTO: " + urlFinal);

  // Libera RAM extra (SoftAP/WebServer) durante o download HTTPS do binario
  bool portalEstavaAtivo = portalWifiAtivo;
  pararPortalWifiTemporariamente();
  WiFi.mode(WIFI_STA);
  delay(150);

  bool sucesso = false;
  String erroLocal = "";

  {
    WiFiClientSecure clientSecure;
    WiFiClient clientPlain;
    HTTPClient http;
    http.setTimeout(TEMPO_HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    bool iniciou = false;
    if (urlFinal.startsWith("https://")) {
      clientSecure.setInsecure();
      iniciou = http.begin(clientSecure, urlFinal);
    } else {
      iniciou = http.begin(clientPlain, urlFinal);
    }

    if (!iniciou) {
      erroLocal = "Falha ao iniciar conexao HTTP OTA";
    } else {
      http.addHeader("X-Device-Id", config.dispositivoId);
      http.addHeader("X-Firmware-Version", VERSAO_FIRMWARE);
      if (strlen(OTA_TOKEN_HTTP) > 0) {
        http.addHeader("Authorization", String("Bearer ") + OTA_TOKEN_HTTP);
      }

      int httpCode = http.GET();
      if (httpCode != HTTP_CODE_OK) {
        erroLocal = "HTTP OTA invalido: " + String(httpCode);
      } else {
        int tamanhoTotal = http.getSize();
        bool tamanhoConhecido = tamanhoTotal > 0;
        if (!Update.begin(tamanhoConhecido ? (size_t)tamanhoTotal : UPDATE_SIZE_UNKNOWN, U_FLASH)) {
          erroLocal = String("Update.begin falhou: ") + Update.errorString();
        } else {
          if (md5Esperado.length() == 32) {
            Update.setMD5(md5Esperado.c_str());
          }

          WiFiClient* stream = http.getStreamPtr();
          uint8_t buf[1024];
          size_t gravado = 0;
          unsigned long ultimoDadoMs = millis();
          int ultimoPctLcd = -1;

          while ((http.connected() || stream->available() > 0) && (!tamanhoConhecido || gravado < (size_t)tamanhoTotal)) {
            size_t disponivel = stream->available();
            if (disponivel > 0) {
              size_t lerAgora = disponivel > sizeof(buf) ? sizeof(buf) : disponivel;
              int lidos = stream->readBytes(buf, lerAgora);
              if (lidos > 0) {
                ultimoDadoMs = millis();
                if (Update.write(buf, (size_t)lidos) != (size_t)lidos) {
                  erroLocal = String("Update.write falhou: ") + Update.errorString();
                  break;
                }
                gravado += (size_t)lidos;
                if (tamanhoConhecido) {
                  int pct = (int)((gravado * 100UL) / (size_t)tamanhoTotal);
                  if (pct != ultimoPctLcd && (pct % 5 == 0 || pct == 100)) {
                    ultimoPctLcd = pct;
                    mostrarLinha(1, "Baixando " + String(pct) + "%");
                  }
                } else {
                  static unsigned long ultimoKbMs = 0;
                  if (millis() - ultimoKbMs >= 500) {
                    ultimoKbMs = millis();
                    mostrarLinha(1, String(gravado / 1024) + " KB");
                  }
                }
              }
            } else {
              if (millis() - ultimoDadoMs >= TIMEOUT_STALL_OTA_MS) {
                erroLocal = "Timeout durante download OTA";
                break;
              }
              delay(10);
            }
            yield();
          }

          if (erroLocal.length() == 0) {
            if (tamanhoConhecido && gravado != (size_t)tamanhoTotal) {
              erroLocal = "Download OTA incompleto (" + String(gravado) + "/" + String(tamanhoTotal) + ")";
            } else if (!Update.end(true)) {
              erroLocal = String("Update.end falhou: ") + Update.errorString();
            } else if (!Update.isFinished()) {
              erroLocal = "Update nao finalizou corretamente";
            } else {
              sucesso = true;
            }
          }

          if (!sucesso) {
            Update.abort();
          }
        }
      }
      http.end();
    }
  }

  if (sucesso) {
    salvarUltimaAssinaturaOtaForcadaNvs(versaoNova, md5Esperado);
    imprimirSerialDevagar("OTA REMOTO CONCLUIDO COM SUCESSO! Reiniciando...");
    mostrarTela("Atualizado!", "Reiniciando...");
    delay(1500);
    ESP.restart();
    return true;
  }

  ultimoErroOta = erroLocal;
  ultimaVersaoOtaFalha = versaoNova;
  ultimaTentativaOtaFalhaMs = millis();
  otaEmAndamento = false;
  imprimirSerialDevagar("FALHA OTA REMOTO: " + erroLocal);
  mostrarTela("Falha no OTA", "mantendo atual");
  delay(1800);

  if (portalEstavaAtivo) {
    iniciarModoConfiguracao();
  }
  voltarParaInicio();
  return false;
}

void processarOtaRemotoPendente() {
  if (otaEmAndamento) return;
  if (!podeRodarOtaAgora()) return;

  if (otaRemotoPendente) {
    otaRemotoPendente = false;
    String url = otaRemotoUrlPendente;
    String ver = otaRemotoVersaoPendente;
    String md5 = otaRemotoMd5Pendente;
    otaRemotoUrlPendente = "";
    otaRemotoVersaoPendente = "";
    otaRemotoMd5Pendente = "";
    executarOtaRemotoUrl(url, ver, md5);
    return;
  }

  if (reinicioRemotoPendente) {
    reinicioRemotoPendente = false;
    if (filaTemPendencias()) {
      sincronizarFilaPendentes(true);
    }
    fluxoAtivo = false;
    desligarBomba();
    mostrarTela("Reiniciando", "comando remoto");
    delay(1200);
    ESP.restart();
  }
}

bool dispositivoPermitidoNoManifestoOta(JsonVariant listaDisp) {
  if (listaDisp.isNull() || !listaDisp.is<JsonArray>()) return true;
  JsonArray arr = listaDisp.as<JsonArray>();
  if (arr.size() == 0) return true;

  String meuId = config.dispositivoId.length() ? config.dispositivoId : dispositivoIdPadraoAtual();
  meuId.trim();
  meuId.toUpperCase();
  String meuMac = macEsp32;
  meuMac.trim();
  meuMac.toUpperCase();

  for (JsonVariant item : arr) {
    if (item.isNull()) continue;
    String alvo = item.as<String>();
    alvo.trim();
    alvo.toUpperCase();
    if (alvo == "TODOS" || alvo == "ALL" || alvo == "*" || alvo == meuId || alvo == meuMac) {
      return true;
    }
  }
  return false;
}

ResultadoCheckOtaGithub checarManifestoGithubOta(bool apenasSeForcar) {
  if (strlen(GITHUB_OTA_MANIFEST_URL) == 0) {
    ultimoStatusGithubOta = "URL do GitHub nao configurada";
    return OTA_GITHUB_ERRO;
  }
  if (otaEmAndamento || otaRemotoPendente) return OTA_GITHUB_ERRO;
  if (WiFi.status() != WL_CONNECTED) {
    ultimoStatusGithubOta = "Sem Wi-Fi conectado";
    return OTA_GITHUB_ERRO;
  }
  if (!podeRodarOtaAgora()) return OTA_GITHUB_ERRO;

  String urlManifesto = String(GITHUB_OTA_MANIFEST_URL);
  urlManifesto.trim();
  urlManifesto += (urlManifesto.indexOf('?') >= 0 ? "&t=" : "?t=") + String(millis());

  String payload = "";
  int codigoHttp = 0;

  {
    WiFiClientSecure client;
    HTTPClient http;
    client.setInsecure();
    http.setTimeout(10000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!http.begin(client, urlManifesto)) {
      ultimoStatusGithubOta = "Falha ao abrir conexao com GitHub";
      imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
      return OTA_GITHUB_ERRO;
    }
    http.addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    http.addHeader("Pragma", "no-cache");
    if (strlen(OTA_TOKEN_HTTP) > 0) {
      http.addHeader("Authorization", String("Bearer ") + OTA_TOKEN_HTTP);
    }
    codigoHttp = http.GET();
    if (codigoHttp == HTTP_CODE_OK) {
      payload = http.getString();
    }
    http.end();
  }

  if (codigoHttp != HTTP_CODE_OK) {
    ultimoStatusGithubOta = "Erro HTTP " + String(codigoHttp) + " ao consultar GitHub";
    imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
    return OTA_GITHUB_ERRO;
  }

  payload.trim();
  DynamicJsonDocument doc(2048);
  DeserializationError erro = deserializeJson(doc, payload);
  if (erro) {
    ultimoStatusGithubOta = "JSON invalido no version.json do GitHub";
    imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta + " (" + String(erro.c_str()) + ")");
    return OTA_GITHUB_ERRO;
  }

  JsonObject raiz = doc["ota"].is<JsonObject>() ? doc["ota"].as<JsonObject>() : doc.as<JsonObject>();

  if (!dispositivoPermitidoNoManifestoOta(raiz["dispositivos"]) || !dispositivoPermitidoNoManifestoOta(raiz["devices"])) {
    ultimoStatusGithubOta = "Ja esta na ultima versao para este SAG";
    imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
    return OTA_GITHUB_JA_ATUALIZADO;
  }

  const char* v1 = raiz["versao"] | "";
  const char* v2 = raiz["version"] | "";
  const char* u1 = raiz["url"] | "";
  const char* u2 = raiz["firmwareUrl"] | "";
  const char* m1 = raiz["md5"] | "";
  bool f1 = raiz["forcar"] | false;
  bool f2 = raiz["force"] | false;

  String otaVersao = (strlen(v1) > 0) ? String(v1) : String(v2);
  String otaUrl = (strlen(u1) > 0) ? String(u1) : String(u2);
  String otaMd5 = String(m1);
  bool otaForcar = f1 || f2;

  otaVersao.trim();
  otaUrl.trim();
  otaMd5.trim();
  otaMd5.toLowerCase();

  if (otaUrl.length() == 0) {
    ultimoStatusGithubOta = "version.json sem campo url";
    imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
    return OTA_GITHUB_ERRO;
  }

  if (!otaUrl.startsWith("http://") && !otaUrl.startsWith("https://") && !otaUrl.startsWith("/")) {
    String baseDir = String(GITHUB_OTA_MANIFEST_URL);
    int ultimaBarra = baseDir.lastIndexOf('/');
    if (ultimaBarra >= 0) {
      otaUrl = baseDir.substring(0, ultimaBarra + 1) + otaUrl;
    }
  }

  if (apenasSeForcar) {
    if (!otaForcar) {
      ultimoStatusGithubOta = "v" + (otaVersao.length() ? otaVersao : String("?")) + " disponivel (forcar=false)";
      return OTA_GITHUB_JA_ATUALIZADO;
    }

    String sigAtual = montarAssinaturaOta(otaVersao, otaMd5);
    String sigSalva = obterUltimaAssinaturaOtaForcadaNvs();
    if (sigSalva.length() > 0 && sigSalva == sigAtual) {
      ultimoStatusGithubOta = "OTA forcado ja aplicado (" + (otaVersao.length() ? otaVersao : String(VERSAO_FIRMWARE)) + ")";
      imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
      return OTA_GITHUB_JA_ATUALIZADO;
    }

    bool versaoDiferente = (otaVersao.length() > 0 && otaVersao != VERSAO_FIRMWARE);
    bool novoMd5Diferente = (otaMd5.length() == 32);

    if (!versaoDiferente && !novoMd5Diferente) {
      ultimoStatusGithubOta = "Ja esta na ultima versao (v" + String(VERSAO_FIRMWARE) + ")";
      return OTA_GITHUB_JA_ATUALIZADO;
    }

    if (ultimaVersaoOtaFalha.length() > 0 && ultimaVersaoOtaFalha == otaVersao &&
        millis() - ultimaTentativaOtaFalhaMs < INTERVALO_RETRY_OTA_FALHA_MS) {
      return OTA_GITHUB_ERRO;
    }
  } else {
    bool precisaAtualizar = otaForcar || (otaVersao.length() > 0 && otaVersao != VERSAO_FIRMWARE);
    if (!precisaAtualizar) {
      ultimoStatusGithubOta = "Ja esta na ultima versao (v" + String(VERSAO_FIRMWARE) + ")";
      imprimirSerialDevagar("OTA GITHUB: " + ultimoStatusGithubOta);
      return OTA_GITHUB_JA_ATUALIZADO;
    }
  }

  otaRemotoUrlPendente = otaUrl;
  otaRemotoVersaoPendente = otaVersao;
  otaRemotoMd5Pendente = otaMd5;
  otaRemotoPendente = true;
  ultimoStatusGithubOta = (otaForcar ? "Atualizacao forcada: v" : "Atualizacao encontrada: v") + (otaVersao.length() ? otaVersao : String("nova"));
  imprimirSerialDevagar("OTA GITHUB AGENDADO: v" + (otaVersao.length() ? otaVersao : String("nova")) + (otaForcar ? " [FORCAR]" : "") + " -> " + otaUrl);
  return OTA_GITHUB_ATUALIZACAO_DISPONIVEL;
}

bool tagsLocaisDisponiveis() {
  if (!LittleFS.exists(ARQ_TAGS)) return false;
  File arquivo = LittleFS.open(ARQ_TAGS, "r"); if (!arquivo || arquivo.size() < 5) { if (arquivo) arquivo.close(); return false; }
  DynamicJsonDocument doc(CAPACIDADE_JSON_TAGS); DeserializationError erro = deserializeJson(doc, arquivo); arquivo.close();
  if (erro) return false;
  JsonArray frentistas = doc["frentistas"].as<JsonArray>(); JsonArray veiculos = doc["veiculos"].as<JsonArray>();
  return frentistas.size() > 0 || veiculos.size() > 0;
}

bool extrairNumeroPositivoJson(JsonVariant val, uint32_t& saida) {
  if (val.isNull()) return false;
  if (val.is<uint32_t>() || val.is<int>() || val.is<long>() || val.is<float>() || val.is<double>()) {
    long v = (long)val.as<double>();
    if (v > 0) {
      saida = (uint32_t)v;
      return true;
    }
  } else if (val.is<const char*>() || val.is<String>()) {
    String s = val.as<String>();
    s.trim();
    if (s.length() > 0 && s != "null") {
      long v = s.toInt();
      if (v > 0) {
        saida = (uint32_t)v;
        return true;
      }
    }
  }
  return false;
}

bool lerKmAtualVeiculo(JsonObject veiculo, uint32_t& kmAtual) {
  const char* camposKm[] = { "kmAtual", "kmRegistrado", "ultimoKm", "kmUltimo", "km_atual", "km_registrado", "ultimo_km", "km", "odometro", "hodometro" };
  const uint8_t totalCampos = sizeof(camposKm) / sizeof(camposKm[0]);
  for (uint8_t i = 0; i < totalCampos; i++) {
    uint32_t valor = 0;
    if (extrairNumeroPositivoJson(veiculo[camposKm[i]], valor)) {
      kmAtual = valor;
      return true;
    }
  }
  return false;
}

String lerPlacaVeiculo(JsonObject veiculo) {
  const char* camposPlaca[] = { "placa", "plate", "placaVeiculo", "placa_veiculo", "identificacao", "nome" };
  const uint8_t totalCampos = sizeof(camposPlaca) / sizeof(camposPlaca[0]);
  for (uint8_t i = 0; i < totalCampos; i++) {
    JsonVariant val = veiculo[camposPlaca[i]];
    if (val.isNull()) continue;
    String texto = val.as<String>();
    texto.trim();
    if (texto.length() > 0 && texto != "null") {
      texto.toUpperCase();
      return texto;
    }
  }
  return "";
}

bool valorJsonVerdadeiro(JsonVariant valor) {
  if (valor.isNull()) return false; if (valor.is<bool>()) return valor.as<bool>(); if (valor.is<int>()) return valor.as<int>() != 0;
  String texto = valor.as<String>(); texto.trim(); texto.toLowerCase(); return texto == "true" || texto == "sim" || texto == "s" || texto == "1" || texto == "adm" || texto == "admin";
}
bool objetoPessoaEhAdm(JsonObject pessoa) {
  if (valorJsonVerdadeiro(pessoa["adm"]) || valorJsonVerdadeiro(pessoa["admin"])) return true;
  String texto = pessoa["tipo"] | ""; texto.trim(); texto.toLowerCase(); if (texto == "adm" || texto == "admin" || texto == "administrador") return true; return false;
}
bool consultarPessoaEmArray(JsonArray pessoas, const String& uid, TipoTag tipo, ConsultaTag& resultado) {
  String uidNormalizado = normalizarTagRfid(uid);
  for (JsonObject pessoa : pessoas) { String tag = pessoa["tag"] | ""; if (normalizarTagRfid(tag) == uidNormalizado) { resultado.tipo = tipo; if (WiFi.status() == WL_CONNECTED) resultado.nome = pessoa["nome"] | ""; return true; } }
  return false;
}

void gravarMapaKmsAtomico(const DynamicJsonDocument& doc) {
  File temp = LittleFS.open("/temp_kms.json", "w");
  if (!temp) return;
  serializeJson(doc, temp);
  temp.flush();
  temp.close();
  LittleFS.remove(ARQ_KMS);
  LittleFS.rename("/temp_kms.json", ARQ_KMS);
}

bool lerKmLocalVeiculo(const String& tag, uint32_t& kmAtual) {
  if (!LittleFS.exists(ARQ_KMS)) return false;
  File arquivo = LittleFS.open(ARQ_KMS, "r"); if (!arquivo) return false;
  DynamicJsonDocument doc(CAPACIDADE_JSON_KMS);
  if (deserializeJson(doc, arquivo)) { arquivo.close(); return false; }
  arquivo.close();
  String chaveNorm = normalizarTagRfid(tag);
  uint32_t valor = 0;
  if (chaveNorm.length() > 0 && extrairNumeroPositivoJson(doc[chaveNorm], valor)) {
    kmAtual = valor;
    return true;
  }
  if (tag.length() > 0 && extrairNumeroPositivoJson(doc[tag], valor)) {
    kmAtual = valor;
    return true;
  }
  return false;
}

void salvarKmLocalVeiculo(const String& tag, uint32_t kmAtual, bool forcarSobrescrita) {
  String chaveNorm = normalizarTagRfid(tag);
  if (chaveNorm.length() == 0) return;
  if (!forcarSobrescrita && kmAtual == 0) return;

  DynamicJsonDocument doc(CAPACIDADE_JSON_KMS);
  if (LittleFS.exists(ARQ_KMS)) {
    File entrada = LittleFS.open(ARQ_KMS, "r");
    if (entrada) {
      if (deserializeJson(doc, entrada)) doc.clear();
      entrada.close();
    }
  }
  JsonObject obj = doc.is<JsonObject>() ? doc.as<JsonObject>() : doc.to<JsonObject>();
  if (chaveNorm != tag && !obj[tag].isNull()) obj.remove(tag);

  uint32_t kmSalvo = 0;
  extrairNumeroPositivoJson(obj[chaveNorm], kmSalvo);
  if (!forcarSobrescrita && kmSalvo > kmAtual) return;

  if (kmAtual == 0) {
    obj.remove(chaveNorm);
  } else {
    obj[chaveNorm] = kmAtual;
  }
  gravarMapaKmsAtomico(doc);
}

void limparKmsAnterioresESalvarMaisNovos(const std::vector<KmTagEnviado>& kmsEnviados) {
  DynamicJsonDocument novoDoc(CAPACIDADE_JSON_KMS);
  JsonObject novoObj = novoDoc.to<JsonObject>();

  // Preserva apenas 1 KM (mais novo) por TAG dos demais veiculos ja salvos, removendo duplicatas/chaves antigas
  if (LittleFS.exists(ARQ_KMS)) {
    File entrada = LittleFS.open(ARQ_KMS, "r");
    if (entrada) {
      DynamicJsonDocument antigoDoc(CAPACIDADE_JSON_KMS);
      if (!deserializeJson(antigoDoc, entrada) && antigoDoc.is<JsonObject>()) {
        for (JsonPair kv : antigoDoc.as<JsonObject>()) {
          String tagNorm = normalizarTagRfid(String(kv.key().c_str()));
          uint32_t kmAnt = 0;
          if (tagNorm.length() > 0 && extrairNumeroPositivoJson(kv.value(), kmAnt) && kmAnt > 0) {
            uint32_t kmExistente = novoObj[tagNorm] | (uint32_t)0;
            if (kmAnt > kmExistente) novoObj[tagNorm] = kmAnt;
          }
        }
      }
      entrada.close();
    }
  }

  // Substitui/apaga os KMs anteriores dos veiculos enviados e grava apenas o KM mais novo de cada veiculo (pela TAG)
  for (size_t i = 0; i < kmsEnviados.size(); i++) {
    if (kmsEnviados[i].tagNorm.length() > 0 && kmsEnviados[i].km > 0) {
      novoObj[kmsEnviados[i].tagNorm] = kmsEnviados[i].km;
    }
  }

  LittleFS.remove(ARQ_KMS);
  gravarMapaKmsAtomico(novoDoc);
  imprimirSerialDevagar("FILA OFFLINE ENVIADA! KMs anteriores apagados; mantido apenas o KM mais novo por veiculo (TAG).");
}

void atualizarKmsLocaisComSite(const std::vector<KmTagEnviado>& veiculosSite, bool filaVazia) {
  DynamicJsonDocument docAntigo(CAPACIDADE_JSON_KMS);
  if (LittleFS.exists(ARQ_KMS)) {
    File entrada = LittleFS.open(ARQ_KMS, "r");
    if (entrada) {
      if (deserializeJson(docAntigo, entrada)) docAntigo.clear();
      entrada.close();
    }
  }

  if (filaVazia) {
    // Sem abastecimentos pendentes: limpa KMs antigos e mantem apenas o KM mais novo de cada veiculo (pela TAG)
    DynamicJsonDocument novoDoc(CAPACIDADE_JSON_KMS);
    JsonObject novoObj = novoDoc.to<JsonObject>();
    for (size_t i = 0; i < veiculosSite.size(); i++) {
      const String& tagNorm = veiculosSite[i].tagNorm;
      if (tagNorm.length() == 0) continue;
      uint32_t kmSite = veiculosSite[i].km;
      if (kmSite > 0) {
        novoObj[tagNorm] = kmSite;
      } else {
        uint32_t kmAnt = 0;
        if (extrairNumeroPositivoJson(docAntigo[tagNorm], kmAnt) && kmAnt > 0) {
          novoObj[tagNorm] = kmAnt;
        }
      }
    }
    gravarMapaKmsAtomico(novoDoc);
  } else {
    // Com pendencias offline na fila: nunca reduz o KM local de uma TAG que ainda tem dados a enviar
    JsonObject obj = docAntigo.is<JsonObject>() ? docAntigo.as<JsonObject>() : docAntigo.to<JsonObject>();
    for (size_t i = 0; i < veiculosSite.size(); i++) {
      const String& tagNorm = veiculosSite[i].tagNorm;
      if (tagNorm.length() == 0) continue;
      uint32_t kmSite = veiculosSite[i].km;
      if (kmSite > 0) {
        if (tagTemPendenciaNaFila(tagNorm)) {
          uint32_t kmAnt = 0;
          extrairNumeroPositivoJson(obj[tagNorm], kmAnt);
          if (kmSite > kmAnt) obj[tagNorm] = kmSite;
        } else {
          obj[tagNorm] = kmSite;
        }
      }
    }
    gravarMapaKmsAtomico(docAntigo);
  }
}

bool sincronizarBlocklist(uint16_t timeoutMs) {
  if (WiFi.status() != WL_CONNECTED || otaEmAndamento) return false;
  unsigned long inicioSyncMs = millis();
  String url = montarEndpoint("/api/iot/blocklist?dispositivoId=" + urlEncode(config.dispositivoId) + "&t=" + String(millis()));
  {
    WiFiClientSecure client; HTTPClient http; client.setInsecure();
    uint32_t timeoutSeg = (timeoutMs + 999UL) / 1000UL;
    if (timeoutSeg < 1) timeoutSeg = 1;
    client.setTimeout(timeoutSeg);
    http.setTimeout(timeoutMs);
    if (!http.begin(client, url)) return false;
    http.addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    http.addHeader("Pragma", "no-cache");
    int codigo = http.GET();
    if (codigo != 200 || (millis() - inicioSyncMs >= timeoutMs)) { http.end(); return false; }
    File arquivoTemp = LittleFS.open("/temp_tags.json", "w"); if (!arquivoTemp) { http.end(); return false; }
    http.writeToStream(&arquivoTemp); arquivoTemp.close(); http.end();
    if (millis() - inicioSyncMs >= timeoutMs) {
      LittleFS.remove("/temp_tags.json");
      return false;
    }
  }
  std::vector<KmTagEnviado> veiculosSite;
  {
    File arquivoLido = LittleFS.open("/temp_tags.json", "r"); if (!arquivoLido) return false;
    DynamicJsonDocument doc(CAPACIDADE_JSON_TAGS); DeserializationError erro = deserializeJson(doc, arquivoLido); arquivoLido.close();
    if (erro) { LittleFS.remove("/temp_tags.json"); return false; }
    bool temListaPessoas = doc["frentistas"].is<JsonArray>() || doc["admins"].is<JsonArray>() || doc["adms"].is<JsonArray>() || doc["administradores"].is<JsonArray>();
    if (!temListaPessoas || !doc["veiculos"].is<JsonArray>()) { LittleFS.remove("/temp_tags.json"); return false; }
    JsonArray veiculos = doc["veiculos"].as<JsonArray>();
    for (JsonObject v : veiculos) {
      String tagNorm = normalizarTagRfid(v["tag"] | "");
      if (tagNorm.length() == 0) continue;
      uint32_t kmSite = 0;
      lerKmAtualVeiculo(v, kmSite);
      KmTagEnviado item;
      item.tagNorm = tagNorm;
      item.km = kmSite;
      veiculosSite.push_back(item);
    }
  }
  LittleFS.remove(ARQ_TAGS); LittleFS.rename("/temp_tags.json", ARQ_TAGS);
  atualizarKmsLocaisComSite(veiculosSite, !filaTemPendencias());
  return true;
}

ConsultaTag consultarTagLocal(const String& uid, bool onlineNoSite, bool ignorarNomeEPlaca) {
  ConsultaTag resultado; resultado.tag = uid; String uidNormalizado = normalizarTagRfid(uid);
  if (ehCartaoAdmLocal(uid)) { resultado.tipo = TAG_ADM; return resultado; }
  File arquivo = LittleFS.open(ARQ_TAGS, "r"); if (!arquivo) return resultado;
  DynamicJsonDocument doc(CAPACIDADE_JSON_TAGS); if (deserializeJson(doc, arquivo)) { arquivo.close(); return resultado; }
  arquivo.close();
  JsonArray frentistas = doc["frentistas"].as<JsonArray>();
  for (JsonObject f : frentistas) {
    String tag = f["tag"] | "";
    if (normalizarTagRfid(tag) == uidNormalizado) {
      resultado.tipo = TAG_FRENTISTA;
      if (!ignorarNomeEPlaca && WiFi.status() == WL_CONNECTED) resultado.nome = f["nome"] | "";
      else resultado.nome = "";
      return resultado;
    }
  }
  JsonArray veiculos = doc["veiculos"].as<JsonArray>();
  for (JsonObject v : veiculos) {
    String tag = v["tag"] | "";
    if (normalizarTagRfid(tag) == uidNormalizado) {
      resultado.tipo = TAG_VEICULO;
      resultado.placa = ignorarNomeEPlaca ? "" : lerPlacaVeiculo(v);
      uint32_t kmApi = 0;
      uint32_t kmLocal = 0;
      uint32_t kmPendente = 0;

      bool temKmApi = lerKmAtualVeiculo(v, kmApi);
      bool temKmLocal = lerKmLocalVeiculo(uid, kmLocal);
      bool temPendenciaTag = obterMaiorKmPendenteTag(uid, kmPendente);

      if (onlineNoSite && WiFi.status() == WL_CONNECTED && !temPendenciaTag) {
        // COM INTERNET: PUXA DO SITE COMO JA FAZ ATUALMENTE E SALVA O KM MAIS NOVO DA TAG LOCALMENTE
        resultado.temKmAtual = temKmApi;
        resultado.kmAtual = temKmApi ? kmApi : 0;
        if (temKmApi) salvarKmLocalVeiculo(uid, kmApi, true);
        imprimirSerialDevagar("TAG VEICULO " + uid + " | PLACA: " + resultado.placa + " -> KM DA API (ONLINE): " + String(resultado.kmAtual));
      } else {
        // OFFLINE (OU API FALHOU / TIMEOUT 8s / TAG COM PENDENCIA): USA O KM MAIS NOVO SALVO LOCALMENTE
        uint32_t melhorKmLocal = temKmLocal ? kmLocal : 0;
        if (temPendenciaTag && kmPendente > melhorKmLocal) melhorKmLocal = kmPendente;

        if (melhorKmLocal > 0) {
          resultado.temKmAtual = true;
          resultado.kmAtual = melhorKmLocal;
          if (!temPendenciaTag && temKmApi && kmApi > melhorKmLocal) {
            resultado.kmAtual = kmApi;
          }
        } else if (temKmApi) {
          resultado.temKmAtual = true;
          resultado.kmAtual = kmApi;
        } else {
          resultado.temKmAtual = false;
          resultado.kmAtual = 0;
        }
        imprimirSerialDevagar("TAG VEICULO " + uid + " | PLACA: " + resultado.placa + " -> KM LOCAL (OFFLINE): " + String(resultado.kmAtual));
      }
      return resultado;
    }
  } return resultado;
}

ConsultaTag consultarTagComApi(const String& uid) {
  // Cartao ADM fica salvo apenas no proprio SAG: nunca pesquisa no site
  if (ehCartaoAdmLocal(uid)) {
    sessaoInternetLenta = false;
    return consultarTagLocal(uid, false, false);
  }

  sessaoInternetLenta = false;
  bool sincronizouSite = false;
  if (WiFi.status() == WL_CONNECTED) {
    bool sinalFraco = (WiFi.RSSI() <= RSSI_WIFI_BAIXO_DBM);
    if (sinalFraco) {
      sessaoInternetLenta = true;
      imprimirSerialDevagar("WIFI FRACO (" + String(WiFi.RSSI()) + " dBm): tentando sincronizar em ate 5s sem nome/placa.");
    }
    mostrarTela("Analisando...", "");
    unsigned long inicioMs = millis();
    sincronizouSite = sincronizarBlocklist(TEMPO_LIMITE_CONSULTA_FRENTISTA_MS);
    unsigned long duracaoMs = millis() - inicioMs;
    if (!sincronizouSite || duracaoMs >= 3000) {
      sessaoInternetLenta = true;
    }
    if (!sincronizouSite) {
      imprimirSerialDevagar("API LENTA/TIMEOUT (>5s) na leitura inicial: usando dados salvos localmente.");
      mostrarTela("Internet lenta", "usando local");
      delay(600);
    }
  } else {
    sessaoInternetLenta = true;
  }
  return consultarTagLocal(uid, sincronizouSite, sessaoInternetLenta);
}

ConsultaTag consultarVeiculoComApi(const String& uid) {
  // Cartao ADM fica salvo apenas no proprio SAG: nunca pesquisa no site
  if (ehCartaoAdmLocal(uid)) {
    return consultarTagLocal(uid, false, sessaoInternetLenta);
  }

  bool sincronizouSite = false;
  if (WiFi.status() == WL_CONNECTED) {
    if (WiFi.RSSI() <= RSSI_WIFI_BAIXO_DBM) {
      sessaoInternetLenta = true;
    }
    mostrarTela("Buscando KM", "no site...");
    unsigned long inicioMs = millis();
    sincronizouSite = sincronizarBlocklist(TEMPO_LIMITE_CONSULTA_KM_VEICULO_MS);
    unsigned long duracaoMs = millis() - inicioMs;
    if (!sincronizouSite || duracaoMs >= 3000) {
      sessaoInternetLenta = true;
    }
    if (!sincronizouSite) {
      imprimirSerialDevagar("API TIMEOUT (>8s) ao buscar KM: usando KM salvo localmente.");
      mostrarTela("Internet lenta", "usando KM local");
      delay(600);
    }
  } else {
    sessaoInternetLenta = true;
  }
  // Quando internet lenta, nao puxa nem mostra placa: foca apenas no KM
  return consultarTagLocal(uid, sincronizouSite, sessaoInternetLenta);
}

void verificarSyncBlocklist() { liberarFluxoAposTimeoutSync(); }
bool podeRodarInternetEmSegundoPlano() { return estado == AGUARDANDO_FRENTISTA || estado == AGUARDANDO_SYNC; }

void migrarFilaLegadaSeExistir() {
  if (!LittleFS.exists(ARQ_FILA_LEGADA)) return;
  File legado = LittleFS.open(ARQ_FILA_LEGADA, "r");
  if (!legado) return;
  DynamicJsonDocument doc(8192);
  DeserializationError erro = deserializeJson(doc, legado);
  legado.close();
  if (!erro && doc.is<JsonArray>()) {
    JsonArray arr = doc.as<JsonArray>();
    if (arr.size() > 0) {
      File destino = LittleFS.open(ARQ_FILA, "a");
      if (destino) {
        for (JsonObject item : arr) {
          String linha;
          serializeJson(item, linha);
          linha.trim();
          if (linha.startsWith("{")) destino.println(linha);
        }
        destino.flush();
        destino.close();
      }
    }
  }
  LittleFS.remove(ARQ_FILA_LEGADA);
}

void garantirFilaJson() {
  migrarFilaLegadaSeExistir();
  if (!LittleFS.exists(ARQ_FILA)) {
    File arquivo = LittleFS.open(ARQ_FILA, "w");
    if (arquivo) arquivo.close();
  }
  contarPendenciasNaFila();
}

uint32_t contarPendenciasNaFila() {
  migrarFilaLegadaSeExistir();
  if (!LittleFS.exists(ARQ_FILA)) {
    totalPendenciasFilaCache = 0;
    return 0;
  }
  File arquivo = LittleFS.open(ARQ_FILA, "r");
  if (!arquivo) {
    totalPendenciasFilaCache = 0;
    return 0;
  }
  uint32_t total = 0;
  while (arquivo.available()) {
    String linha = arquivo.readStringUntil('\n');
    linha.trim();
    if (linha.startsWith("{")) total++;
  }
  arquivo.close();
  totalPendenciasFilaCache = total;
  return total;
}

bool filaTemPendencias() {
  return contarPendenciasNaFila() > 0;
}

bool obterMaiorKmPendenteTag(const String& tag, uint32_t& kmMaior) {
  kmMaior = 0;
  migrarFilaLegadaSeExistir();
  if (!LittleFS.exists(ARQ_FILA)) return false;
  String tagNorm = normalizarTagRfid(tag);
  if (tagNorm.length() == 0) return false;

  File arquivo = LittleFS.open(ARQ_FILA, "r");
  if (!arquivo) return false;
  bool encontrouTag = false;
  while (arquivo.available()) {
    String linha = arquivo.readStringUntil('\n');
    linha.trim();
    if (!linha.startsWith("{")) continue;
    DynamicJsonDocument doc(1024);
    if (deserializeJson(doc, linha)) continue;
    String tagItem = doc["veiculoTag"] | "";
    if (normalizarTagRfid(tagItem) == tagNorm) {
      encontrouTag = true;
      uint32_t kmItem = 0;
      if (extrairNumeroPositivoJson(doc["kmRegistrado"], kmItem) && kmItem > kmMaior) {
        kmMaior = kmItem;
      }
    }
  }
  arquivo.close();
  return encontrouTag;
}

bool tagTemPendenciaNaFila(const String& tag) {
  uint32_t kmIgnorado = 0;
  return obterMaiorKmPendenteTag(tag, kmIgnorado);
}

// Modo offline: NUNCA exclui ou sobrescreve abastecimentos anteriores — sempre acrescenta (append) no final do arquivo!
void adicionarRegistroNaFila(DynamicJsonDocument& registro) {
  garantirFilaJson();
  String linha;
  serializeJson(registro, linha);
  linha.trim();
  if (!linha.startsWith("{")) return;

  File arquivo = LittleFS.open(ARQ_FILA, "a");
  if (!arquivo) {
    imprimirSerialDevagar("ERRO: Nao foi possivel abrir fila_pendente.jsonl para gravar!");
    return;
  }
  arquivo.println(linha);
  arquivo.flush();
  arquivo.close();
  uint32_t total = contarPendenciasNaFila();
  imprimirSerialDevagar("SALVO NA FILA OFFLINE (Total pendentes: " + String(total) + "): " + linha);
}

void arquivarRegistroRejeitado(const String& jsonLinha, int codigoHttp, const String& motivo) {
  File arquivo = LittleFS.open(ARQ_FILA_REJEITADA, "a");
  if (arquivo) {
    DynamicJsonDocument doc(1536);
    doc["http"] = codigoHttp;
    doc["motivo"] = motivo;
    doc["registro"] = jsonLinha;
    String linhaOut;
    serializeJson(doc, linhaOut);
    arquivo.println(linhaOut);
    arquivo.flush();
    arquivo.close();
  }
  imprimirSerialDevagar("REGISTRO REJEITADO (HTTP " + String(codigoHttp) + ") movido para /fila_rejeitada.jsonl para nao travar a fila. Motivo: " + motivo);
}

bool respostaIndicaErroDispositivo(int codigoHttp, const String& resposta) {
  if (codigoHttp == 401 || codigoHttp == 403) return true;
  String r = resposta;
  r.toLowerCase();
  return r.indexOf("dispositivo") >= 0 || r.indexOf("device") >= 0 ||
         r.indexOf("nao cadastrado") >= 0 || r.indexOf("não cadastrado") >= 0;
}

bool enviarRegistroAbastecimento(DynamicJsonDocument& registro, int* codigoHttpOut, String* respostaOut) {
  if (WiFi.status() != WL_CONNECTED) {
    imprimirSerialDevagar("ENVIO FALHOU: WiFi desconectado.");
    if (codigoHttpOut) *codigoHttpOut = 0;
    if (respostaOut) *respostaOut = "WiFi desconectado";
    return false;
  }
  String body;
  serializeJson(registro, body);
  String url = montarEndpoint("/api/iot/registrar");
  int codigo = 0;
  String resposta = "";
  for (uint8_t tentativa = 1; tentativa <= 2; tentativa++) {
    codigo = 0;
    resposta = "";
    if (httpPostJson(url, body, codigo, resposta)) {
      if (codigoHttpOut) *codigoHttpOut = codigo;
      if (respostaOut) *respostaOut = resposta;
      imprimirSerialDevagar("REGISTRO ENVIADO OK (HTTP " + String(codigo) + ")");
      return true;
    }
    imprimirSerialDevagar("FALHA ENVIO (tentativa " + String(tentativa) + ") HTTP=" + String(codigo) + " RESP=" + resposta);
    if (codigo >= 400 && codigo < 500 && codigo != 408 && codigo != 429) break;
    if (tentativa < 2) delay(400);
  }
  if (codigoHttpOut) *codigoHttpOut = codigo;
  if (respostaOut) *respostaOut = resposta;
  return false;
}

bool persistirFilaAtualizada(const std::vector<ItemFilaPendente>& itensRetidos, const std::vector<ItemFilaPendente>& itens, size_t proximoIndice, bool temMaisNoArquivo, size_t& posRestanteArquivo) {
  if (itensRetidos.empty() && proximoIndice >= itens.size() && !temMaisNoArquivo) {
    LittleFS.remove(ARQ_FILA);
    File vazio = LittleFS.open(ARQ_FILA, "w");
    if (vazio) vazio.close();
    posRestanteArquivo = 0;
    totalPendenciasFilaCache = 0;
    return true;
  }

  File temp = LittleFS.open("/temp_fila.jsonl", "w");
  if (!temp) return false;
  for (size_t i = 0; i < itensRetidos.size(); i++) {
    temp.println(itensRetidos[i].jsonLinha);
  }
  for (size_t i = proximoIndice; i < itens.size(); i++) {
    temp.println(itens[i].jsonLinha);
  }
  temp.flush();
  size_t novaPosRestante = temp.position();

  if (temMaisNoArquivo) {
    File orig = LittleFS.open(ARQ_FILA, "r");
    if (!orig) {
      temp.close();
      LittleFS.remove("/temp_fila.jsonl");
      return false;
    }
    if (!orig.seek(posRestanteArquivo)) {
      orig.close();
      temp.close();
      LittleFS.remove("/temp_fila.jsonl");
      return false;
    }
    uint8_t buf[256];
    while (orig.available()) {
      size_t lidos = orig.read(buf, sizeof(buf));
      if (lidos > 0) temp.write(buf, lidos);
    }
    orig.close();
  }

  temp.flush();
  temp.close();
  LittleFS.remove(ARQ_FILA);
  if (!LittleFS.rename("/temp_fila.jsonl", ARQ_FILA)) return false;
  posRestanteArquivo = novaPosRestante;
  contarPendenciasNaFila();
  return true;
}

void registrarKmMaisNovoEnviado(std::vector<KmTagEnviado>& lista, const String& tag, uint32_t km) {
  String tagNorm = normalizarTagRfid(tag);
  if (tagNorm.length() == 0 || km == 0) return;
  for (size_t i = 0; i < lista.size(); i++) {
    if (lista[i].tagNorm == tagNorm) {
      // Em ordem cronologica (mais antigo -> mais novo), o ultimo enviado substitui o anterior
      lista[i].km = km;
      return;
    }
  }
  KmTagEnviado item;
  item.tagNorm = tagNorm;
  item.km = km;
  lista.push_back(item);
}

void sincronizarFilaPendentes(bool forcarAgora) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!forcarAgora && !podeRodarInternetEmSegundoPlano()) return;
  if (!forcarAgora && ultimoFilaMs > 0 && millis() - ultimoFilaMs < INTERVALO_FILA_MS) return;
  ultimoFilaMs = millis();

  migrarFilaLegadaSeExistir();
  if (!LittleFS.exists(ARQ_FILA)) {
    totalPendenciasFilaCache = 0;
    return;
  }

  uint32_t totalAntes = contarPendenciasNaFila();
  if (totalAntes == 0) return;
  imprimirSerialDevagar("SINCRONIZANDO FILA OFFLINE: " + String(totalAntes) + " pendente(s)...");

  std::vector<KmTagEnviado> kmsMaisNovosEnviados;
  bool enviouAlgum = false;
  bool houve4xx = false;
  bool falhaRede = false;
  ultimaSincronizacaoTeveErroRede = false;

  while (WiFi.status() == WL_CONNECTED) {
    File entrada = LittleFS.open(ARQ_FILA, "r");
    if (!entrada) return;

    std::vector<ItemFilaPendente> itens;
    uint32_t seq = 0;
    size_t posRestanteArquivo = 0;
    bool temMaisNoArquivo = false;

    while (entrada.available()) {
      if (itens.size() >= MAX_ITENS_LOTE_FILA) {
        posRestanteArquivo = entrada.position();
        temMaisNoArquivo = true;
        break;
      }
      String linha = entrada.readStringUntil('\n');
      linha.trim();
      if (!linha.startsWith("{")) continue;
      DynamicJsonDocument doc(1024);
      if (deserializeJson(doc, linha)) continue;
      ItemFilaPendente item;
      item.jsonLinha = linha;
      item.dataHora = doc["dataHora"] | "";
      item.dataHora.trim();
      if (item.dataHora == "null") item.dataHora = "";
      item.ordemOriginal = seq++;
      itens.push_back(item);
    }
    entrada.close();

    if (itens.empty()) {
      if (!temMaisNoArquivo) {
        LittleFS.remove(ARQ_FILA);
        File vazio = LittleFS.open(ARQ_FILA, "w");
        if (vazio) vazio.close();
        totalPendenciasFilaCache = 0;
      }
      break;
    }

    // Ordena rigorosamente por data e hora crescente (mais antigo -> mais recente)
    std::sort(itens.begin(), itens.end(), [](const ItemFilaPendente& a, const ItemFilaPendente& b) {
      bool aTemData = a.dataHora.length() >= 19;
      bool bTemData = b.dataHora.length() >= 19;
      if (aTemData && bTemData && a.dataHora != b.dataHora) {
        return a.dataHora < b.dataHora;
      }
      return a.ordemOriginal < b.ordemOriginal;
    });

    std::vector<ItemFilaPendente> itensRetidos;
    // Envia um a um em ordem cronologica; erros 4xx de um registro especifico nao travam os demais
    for (size_t i = 0; i < itens.size(); i++) {
      DynamicJsonDocument registro(1024);
      if (deserializeJson(registro, itens[i].jsonLinha)) {
        persistirFilaAtualizada(itensRetidos, itens, i + 1, temMaisNoArquivo, posRestanteArquivo);
        continue;
      }

      uint8_t tentativas4xx = registro["_tentativas4xx"] | (uint8_t)0;
      registro.remove("_tentativas4xx");

      // Normaliza litros limpo no JSON mesmo para registros antigos da fila
      if (!registro["litros"].isNull()) {
        String litrosRaw;
        serializeJson(registro["litros"], litrosRaw);
        float litrosVal = (float)litrosRaw.toDouble();
        if (litrosVal > 0.0f) {
          registro["litros"] = serialized(formatarLitrosJsonLimpo(litrosVal));
        }
      }

      // Garante dataHora valida caso tenha sido gravado offline sem hora sincronizada
      String dh = registro["dataHora"] | "";
      if (dh.length() == 0) {
        String agoraIso = dataHoraUtcIso();
        if (agoraIso.length() > 0) registro["dataHora"] = agoraIso;
      }

      int codigoHttp = 0;
      String respostaHttp = "";
      if (enviarRegistroAbastecimento(registro, &codigoHttp, &respostaHttp)) {
        enviouAlgum = true;
        String veicTag = registro["veiculoTag"] | "";
        uint32_t kmReg = 0;
        if (veicTag.length() > 0 && veicTag != "null" && extrairNumeroPositivoJson(registro["kmRegistrado"], kmReg)) {
          registrarKmMaisNovoEnviado(kmsMaisNovosEnviados, veicTag, kmReg);
        }
        persistirFilaAtualizada(itensRetidos, itens, i + 1, temMaisNoArquivo, posRestanteArquivo);
      } else if (codigoHttp >= 400 && codigoHttp < 500 && codigoHttp != 408 && codigoHttp != 429) {
        if (respostaIndicaErroDispositivo(codigoHttp, respostaHttp)) {
          // Dispositivo ainda nao cadastrado/autorizado no site: preserva tudo na fila e tenta depois
          falhaRede = true;
          ultimaSincronizacaoTeveErroRede = true;
          break;
        }
        houve4xx = true;
        tentativas4xx++;
        if (tentativas4xx >= MAX_TENTATIVAS_4XX_FILA) {
          arquivarRegistroRejeitado(itens[i].jsonLinha, codigoHttp, respostaHttp);
        } else {
          registro["_tentativas4xx"] = tentativas4xx;
          String linhaAtualizada;
          serializeJson(registro, linhaAtualizada);
          ItemFilaPendente retido = itens[i];
          retido.jsonLinha = linhaAtualizada;
          itensRetidos.push_back(retido);
          imprimirSerialDevagar("REGISTRO RECUSADO (HTTP " + String(codigoHttp) + ", tentativa " + String(tentativas4xx) + "/" + String(MAX_TENTATIVAS_4XX_FILA) + "): seguindo com os demais da fila.");
        }
        persistirFilaAtualizada(itensRetidos, itens, i + 1, temMaisNoArquivo, posRestanteArquivo);
      } else {
        falhaRede = true;
        ultimaSincronizacaoTeveErroRede = true;
        break;
      }
    }

    if (falhaRede || !temMaisNoArquivo || !itensRetidos.empty()) {
      break;
    }
  }

  uint32_t restantes = contarPendenciasNaFila();
  if (enviouAlgum || houve4xx) {
    imprimirSerialDevagar("FILA OFFLINE ATUALIZADA: " + String(restantes) + " pendente(s) restante(s).");
  }

  // Apos TODOS os abastecimentos offline serem enviados, apaga os KMs anteriores e salva apenas o mais novo por veiculo (TAG)
  if (enviouAlgum && !falhaRede && restantes == 0) {
    limparKmsAnterioresESalvarMaisNovos(kmsMaisNovosEnviados);
  }
}

String lerUidRfid() {
  if (!rfid.PICC_IsNewCardPresent()) return ""; if (!rfid.PICC_ReadCardSerial()) return ""; String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) { if (rfid.uid.uidByte[i] < 0x10) uid += "0"; uid += String(rfid.uid.uidByte[i], HEX); if (i + 1 < rfid.uid.size) uid += ":"; }
  uid.toUpperCase(); rfid.PICC_HaltA(); rfid.PCD_StopCrypto1(); unsigned long agora = millis();
  if (uid == ultimoUidLido && agora - ultimoUidMs < 1500) return "";
  ultimoUidLido = uid; ultimoUidMs = agora; return uid;
}

bool pinoAceitaSaida(uint8_t pino) { return pino != 34 && pino != 35 && pino != 36 && pino != 37 && pino != 38 && pino != 39; }
void configurarPinoEntradaTeclado(uint8_t pino) { pinMode(pino, pinoAceitaSaida(pino) ? INPUT_PULLUP : INPUT); }
void deixarTecladoEmRepouso() { for (uint8_t i = 0; i < 4; i++) configurarPinoEntradaTeclado(PINOS_TECLADO_LINHAS[i]); for (uint8_t i = 0; i < 3; i++) configurarPinoEntradaTeclado(PINOS_TECLADO_COLUNAS[i]); }
void configurarTeclado() { deixarTecladoEmRepouso(); }

char lerTeclaPorLinhas() {
  for (uint8_t linha = 0; linha < 4; linha++) {
    uint8_t pinoLinha = PINOS_TECLADO_LINHAS[linha]; if (!pinoAceitaSaida(pinoLinha)) continue;
    pinMode(pinoLinha, OUTPUT); digitalWrite(pinoLinha, LOW); delayMicroseconds(80);
    for (uint8_t coluna = 0; coluna < 3; coluna++) { uint8_t pinoColuna = PINOS_TECLADO_COLUNAS[coluna]; configurarPinoEntradaTeclado(pinoColuna); if (digitalRead(pinoColuna) == LOW) { configurarPinoEntradaTeclado(pinoLinha); return MAPA_TECLADO[linha][coluna]; } }
    configurarPinoEntradaTeclado(pinoLinha);
  } return '\0';
}

char lerTeclaPorColunas() {
  deixarTecladoEmRepouso();
  for (uint8_t coluna = 0; coluna < 3; coluna++) {
    uint8_t pinoColuna = PINOS_TECLADO_COLUNAS[coluna]; if (!pinoAceitaSaida(pinoColuna)) continue;
    pinMode(pinoColuna, OUTPUT); digitalWrite(pinoColuna, LOW); delayMicroseconds(120);
    for (uint8_t linha = 0; linha < 4; linha++) { uint8_t pinoLinha = PINOS_TECLADO_LINHAS[linha]; configurarPinoEntradaTeclado(pinoLinha); if (digitalRead(pinoLinha) == LOW) { deixarTecladoEmRepouso(); return MAPA_TECLADO[linha][coluna]; } }
    configurarPinoEntradaTeclado(pinoColuna);
  } deixarTecladoEmRepouso(); return '\0';
}
char lerTeclaHardware() { char tecla = lerTeclaPorLinhas(); if (tecla != '\0') return tecla; return lerTeclaPorColunas(); }
char lerTeclaSerial() { if (!Serial.available()) return '\0'; char tecla = Serial.read(); if ((tecla >= '0' && tecla <= '9') || tecla == '*' || tecla == '#') return tecla; return '\0'; }
char lerTeclaNumerica() {
  char tecla = lerTeclaSerial(); if (tecla == '\0') tecla = lerTeclaHardware();
  if (tecla == '\0') { tecladoLiberado = true; ultimaTeclaLida = '\0'; return '\0'; }
  if (!tecladoLiberado && tecla == ultimaTeclaLida) return '\0';
  tecladoLiberado = false; ultimaTeclaLida = tecla; return tecla;
}

void limparSessao() { sessao = SessaoAbastecimento(); kmDigitado = ""; cancelamentoVeioDoAbastecimento = false; sessaoInternetLenta = false; }
void entrarTelaSync() { estado = AGUARDANDO_SYNC; inicioTelaSyncMs = millis(); mostrarTela("Sincronizando", "aguarde..."); atualizarStatusInternetLcd(true); }
void liberarFluxoAposTimeoutSync() { if (estado != AGUARDANDO_SYNC) return; if (millis() - inicioTelaSyncMs < TEMPO_MAX_TELA_SYNC_MS) return; estado = AGUARDANDO_FRENTISTA; mostrarTela("Aproxime cracha", "frentista"); atualizarStatusInternetLcd(true); }

void voltarParaInicio() {
  fluxoAtivo = false; desligarBomba(); zerarPulsos(); limparSessao();
  if (!admLocalConfigurado()) { estado = CADASTRANDO_ADM; mostrarTela("Cadastrando ADM", ""); atualizarStatusInternetLcd(true); return; }
  estado = AGUARDANDO_FRENTISTA; mostrarTela("Aproxime cracha", "frentista"); atualizarStatusInternetLcd(true);
}

String tituloTelaKm() {
  if (sessao.veiculoPlaca.length() > 0) {
    return "KM " + sessao.veiculoPlaca;
  }
  return "KM atual";
}

void pedirKm() { kmDigitado = ""; sessao.kmRegistrado = 0; sessao.kmInformado = false; estado = AGUARDANDO_KM; mostrarTela(tituloTelaKm(), "KM:_"); atualizarStatusInternetLcd(true); }
void atualizarTelaKm() { String texto = "KM:"; texto += kmDigitado.length() ? kmDigitado : "_"; mostrarLinha(0, tituloTelaKm()); mostrarLinha(1, texto); atualizarStatusInternetLcd(true); }

void iniciarAbastecimento() {
  sessao.ativa = true; 
  sessao.dataHora = dataHoraUtcIso(); 
  
  ultimoPulsoObservado = 0; 
  ultimaTelaLitrosMs = 0; 
  ultimoLogFluxoMs = 0; 
  ultimoFluxoMs = millis();
  
  ligarBomba();       
  delay(250);
  
  zerarPulsos();               
  ultimoTempoPulso = micros(); 
  fluxoAtivo = true;           
  
  estado = ABASTECENDO; 
  mostrarTela("Pode abastecer", "0,0 L");
}

void montarRegistroAtual(DynamicJsonDocument& doc, float litros) {
  doc.clear();
  doc["dispositivoId"] = config.dispositivoId;
  doc["versaoFirmware"] = VERSAO_FIRMWARE; 
  if (sessao.liberarSemKm) {
    doc["frentistaTag"] = nullptr;
    doc["veiculoTag"] = nullptr;
    doc["kmRegistrado"] = nullptr;
  } else {
    doc["frentistaTag"] = sessao.frentistaTag;
    doc["veiculoTag"] = sessao.veiculoTag;
    if (sessao.kmInformado) doc["kmRegistrado"] = sessao.kmRegistrado;
    else doc["kmRegistrado"] = nullptr;
  }
  doc["litros"] = serialized(formatarLitrosJsonLimpo(litros));
  String dh = sessao.dataHora.length() > 0 ? sessao.dataHora : dataHoraUtcIso();
  if (dh.length() > 0) doc["dataHora"] = dh;
}

void processarFinalizacao() {
  estado = PROCESSANDO_FINALIZACAO;
  fluxoAtivo = false;
  desligarBomba();
  float litros = obterLitros();
  String mostrador = formatarMostradorAtual();
  mostrarTela("Finalizando", mostrador + " L");
  
  // SE FOI CANCELADO (SEM LITROS), NÃO SALVA KM NEM REGISTRO LOCALMENTE
  if (litros <= 0.001) {
    mostrarTela("Sem litros", "cancelado");
    delay(1800);
    voltarParaInicio();
    return;
  }
  
  delay(250);
  
  // SÓ SALVA O KM LOCALMENTE SE O ABASTECIMENTO REALMENTE OCORREU (E NÃO FOR ADM SEM KM)
  if (sessao.kmInformado && !sessao.liberarSemKm) {
    salvarKmLocalVeiculo(sessao.veiculoTag, sessao.kmRegistrado, true);
  }
  
  // MONTA O REGISTRO (TANTO NORMAL QUANTO ADM) E TENTA ENVIAR; SE ESTIVER OFFLINE, SALVA TODOS NO SAG
  DynamicJsonDocument registro(1024);
  montarRegistroAtual(registro, litros);
  bool enviadoAgora = false;
  if (WiFi.status() == WL_CONNECTED) {
    ultimaSincronizacaoTeveErroRede = false;
    if (filaTemPendencias()) {
      // Envia primeiro os abastecimentos offline mais antigos em ordem cronologica
      sincronizarFilaPendentes(true);
    }
    if (!ultimaSincronizacaoTeveErroRede) {
      enviadoAgora = enviarRegistroAbastecimento(registro);
    }
    if (!enviadoAgora) {
      adicionarRegistroNaFila(registro);
    }
  } else {
    adicionarRegistroNaFila(registro);
  }

  if (enviadoAgora) {
    mostrarTela("Registrado", mostrador + " L");
  } else {
    mostrarTela("Salvo local", "envia depois");
  }
  delay(2200);
  voltarParaInicio();
}

void confirmarKmEIniciarAbastecimento() {
  if (kmDigitado.length() == 0) { mostrarTela("Erro: Digite o", "KM do veiculo"); delay(1500); atualizarTelaKm(); return; }
  uint32_t kmInformado = kmDigitado.toInt();
  if (kmInformado == 0) { mostrarTela("Erro: KM zerado", "Digite > 0"); kmDigitado = ""; delay(1500); atualizarTelaKm(); return; }
  
  // REGRA RIGOROSA: BLOQUEIA KM MENOR OU IGUAL
  if (sessao.temKmMinimoVeiculo && kmInformado <= sessao.kmMinimoVeiculo) { 
    mostrarTela("KM Invalido", "Deve ser maior"); 
    kmDigitado = ""; 
    delay(1800); 
    atualizarTelaKm(); 
    return; 
  }
  
  // GUARDA NA SESSÃO, MAS NÃO SALVA NA MEMÓRIA FLASH ANTES DE CONCLUIR O ABASTECIMENTO
  sessao.kmRegistrado = kmInformado; 
  sessao.kmInformado = true; 
  iniciarAbastecimento();
}

void processarTecladoKm() {
  if (estado != AGUARDANDO_KM) return;
  char tecla = lerTeclaNumerica(); if (tecla == '\0') return;
  if (tecla >= '0' && tecla <= '9') { if (kmDigitado.length() < 7) kmDigitado += tecla; atualizarTelaKm(); return; }
  if (tecla == '#') { 
    if (kmDigitado.length() > 0) { 
      kmDigitado.remove(kmDigitado.length() - 1); atualizarTelaKm(); delay(150); 
    } else { 
      cancelamentoVeioDoAbastecimento = false;
      estado = CONFIRMANDO_CANCELAMENTO; 
      mostrarTela("Deseja Cancelar?", ""); 
      delay(200); 
    } 
    return; 
  }
  if (tecla == '*') confirmarKmEIniciarAbastecimento();
}

void processarTecladoCancelamento() {
  if (estado != CONFIRMANDO_CANCELAMENTO) return;
  char tecla = lerTeclaNumerica(); if (tecla == '\0') return;
  if (tecla == '*') { 
    // CANCELA DIRETO E DESCARTA TUDO SEM SALVAR LOCALMENTE
    mostrarTela("Operacao", "Cancelada!"); 
    delay(1500); 
    voltarParaInicio(); 
  } else if (tecla == '#') { 
    if (cancelamentoVeioDoAbastecimento) {
      cancelamentoVeioDoAbastecimento = false;
      ligarBomba();
      delay(250);
      ultimoTempoPulso = micros();
      ultimoFluxoMs = millis();
      fluxoAtivo = true;
      estado = ABASTECENDO;
      mostrarTela("Abastecendo", formatarMostradorAtual() + " L");
    } else {
      estado = AGUARDANDO_KM; 
      atualizarTelaKm(); 
    }
    delay(200); 
  }
}

void processarTecladoAtalhoOta() {
  if (estado == AGUARDANDO_ADM_OTA) {
    if (millis() - inicioAguardandoAdmOtaMs >= TEMPO_TIMEOUT_ADM_OTA_MS) {
      mostrarTela("Tempo esgotado", "voltando...");
      delay(1200);
      voltarParaInicio();
      return;
    }
    char tecla = lerTeclaNumerica();
    if (tecla == '#') {
      mostrarTela("Atualizacao", "cancelada");
      delay(1200);
      voltarParaInicio();
    }
    return;
  }

  if (estado != AGUARDANDO_FRENTISTA && estado != AGUARDANDO_SYNC) return;
  char tecla = lerTeclaNumerica();
  if (tecla == '2') {
    cancelarTelaCartaoNaoAutorizado();
    estado = AGUARDANDO_ADM_OTA;
    inicioAguardandoAdmOtaMs = millis();
    mostrarTela("Modo atualizacao", "Passe o ADM");
    atualizarStatusInternetLcd(true);
    imprimirSerialDevagar("TECLA 2 PRESSIONADA: Aguardando cartao ADM para verificar atualizacao.");
    delay(200);
  }
}

void mostrarTelaFluxoAtual() {
  switch (estado) {
    case CADASTRANDO_ADM: mostrarTela("Cadastrando ADM", ""); break;
    case AGUARDANDO_SYNC: mostrarTela("Sincronizando", "aguarde..."); break;
    case AGUARDANDO_FRENTISTA: mostrarTela("Aproxime cracha", "frentista"); break; case AGUARDANDO_VEICULO: mostrarTela("Aproxime cracha", "Veiculo"); break;
    case AGUARDANDO_KM: atualizarTelaKm(); break; case CONFIRMANDO_CANCELAMENTO: mostrarTela("Deseja Cancelar?", ""); break;
    case ABASTECENDO: mostrarTela("Abastecendo", formatarMostradorAtual() + " L"); break; case PROCESSANDO_FINALIZACAO: break;
    case AGUARDANDO_ADM_OTA: mostrarTela("Modo atualizacao", "Passe o ADM"); break;
  } atualizarStatusInternetLcd(true);
}

void mostrarCartaoNaoAutorizado(const String& uid) { uidCartaoNaoAutorizado = uid; inicioTelaCartaoNaoAutorizadoMs = millis(); telaCartaoNaoAutorizadoAtiva = true; mostrarTela("Nao autorizado", uidCartaoNaoAutorizado); }
void cancelarTelaCartaoNaoAutorizado() { telaCartaoNaoAutorizadoAtiva = false; uidCartaoNaoAutorizado = ""; }
void processarTelaCartaoNaoAutorizado() { if (!telaCartaoNaoAutorizadoAtiva) return; if (millis() - inicioTelaCartaoNaoAutorizadoMs < TEMPO_TELA_CARTAO_NAO_AUTORIZADO_MS) return; cancelarTelaCartaoNaoAutorizado(); mostrarTelaFluxoAtual(); }

void mostrarBoasVindasOnline(const String& nome) {
  if (!sessaoInternetLenta && WiFi.status() == WL_CONNECTED && nome.length() > 0) {
    mostrarTela("Bem-vindo", nome);
    delay(TEMPO_BOAS_VINDAS_MS);
  }
}

void mostrarPlacaVeiculo(const String& placa) {
  if (!sessaoInternetLenta && placa.length() > 0) {
    mostrarTela("Veiculo", placa);
    delay(TEMPO_MOSTRAR_PLACA_MS);
  }
}

void iniciarAbastecimentoAdm(const String& uid, const ConsultaTag& tag) {
  mostrarBoasVindasOnline(tag.nome);
  limparSessao(); sessao.frentistaTag = uid; sessao.veiculoTag = uid;
  sessao.liberarSemKm = true; iniciarAbastecimento();
}

void processarCartao(const String& uid) {
  if (estado == CADASTRANDO_ADM) { cancelarTelaCartaoNaoAutorizado(); salvarAdmLocalNvs(uid); mostrarTela("ADM salvo", ""); delay(1500); voltarParaInicio(); return; }

  // MODO ATUALIZACAO (acionado pela tecla 2): exige cartao ADM antes de checar e entrar em atualizacao
  if (estado == AGUARDANDO_ADM_OTA) {
    bool ehAdm = ehCartaoAdmLocal(uid);
    if (!ehAdm) {
      ConsultaTag tagLocal = consultarTagLocal(uid, false);
      if (tagLocal.tipo == TAG_ADM) ehAdm = true;
    }
    if (!ehAdm) {
      mostrarTela("Apenas cartao", "ADM autorizado");
      imprimirSerialDevagar("OTA BLOQUEADO: Cartao nao e ADM (" + uid + ")");
      delay(1800);
      inicioAguardandoAdmOtaMs = millis();
      mostrarTela("Modo atualizacao", "Passe o ADM");
      atualizarStatusInternetLcd(true);
      return;
    }

    cancelarTelaCartaoNaoAutorizado();
    if (WiFi.status() != WL_CONNECTED) {
      mostrarTela("Sem WiFi", "Conecte primeiro");
      imprimirSerialDevagar("OTA CANCELADO: Sem Wi-Fi conectado.");
      delay(2200);
      voltarParaInicio();
      return;
    }

    mostrarTela("Verificando", "atualizacao...");
    ResultadoCheckOtaGithub res = checarManifestoGithubOta();

    if (res == OTA_GITHUB_ATUALIZACAO_DISPONIVEL && otaRemotoPendente) {
      otaRemotoPendente = false;
      String url = otaRemotoUrlPendente;
      String ver = otaRemotoVersaoPendente;
      String md5 = otaRemotoMd5Pendente;
      otaRemotoUrlPendente = "";
      otaRemotoVersaoPendente = "";
      otaRemotoMd5Pendente = "";
      mostrarTela("Modo atualizacao", ver.length() ? ("v" + ver) : "Iniciando...");
      delay(1200);
      executarOtaRemotoUrl(url, ver, md5);
      return;
    }

    if (res == OTA_GITHUB_JA_ATUALIZADO) {
      mostrarTela("Ultima versao!", String("Versao: v") + VERSAO_FIRMWARE);
      delay(2500);
      voltarParaInicio();
      return;
    }

    mostrarTela("Erro ao buscar", "atualizacao");
    delay(2500);
    voltarParaInicio();
    return;
  }

  // FINALIZACAO INSTANTANEA: se estiver abastecendo, verifica o cracha imediatamente SEM chamar a API
  if (estado == ABASTECENDO) {
    if (normalizarTagRfid(uid) == normalizarTagRfid(sessao.frentistaTag)) {
      cancelarTelaCartaoNaoAutorizado();
      processarFinalizacao();
    } else {
      mostrarCartaoNaoAutorizado(uid);
    }
    return;
  }

  // CARTAO ADM LOCAL: salvo apenas no proprio SAG, libera instantaneamente SEM consultar o site
  if (ehCartaoAdmLocal(uid) && estado != PROCESSANDO_FINALIZACAO) {
    cancelarTelaCartaoNaoAutorizado();
    ConsultaTag tagAdm;
    tagAdm.tipo = TAG_ADM;
    tagAdm.tag = uid;
    iniciarAbastecimentoAdm(uid, tagAdm);
    return;
  }

  bool estavaAguardandoSync = estado == AGUARDANDO_SYNC; if (estado == AGUARDANDO_SYNC) mostrarTela("Analisando...", "");
  ConsultaTag tag;
  if (estado == AGUARDANDO_VEICULO) {
    tag = sessao.liberarSemKm ? consultarTagLocal(uid) : consultarVeiculoComApi(uid);
  } else {
    tag = consultarTagComApi(uid);
  }
  if (estavaAguardandoSync) estado = AGUARDANDO_FRENTISTA; if (tag.tipo != TAG_NAO_ENCONTRADA) cancelarTelaCartaoNaoAutorizado();
  
  if (tag.tipo == TAG_ADM && estado != ABASTECENDO && estado != PROCESSANDO_FINALIZACAO) { 
    iniciarAbastecimentoAdm(uid, tag); return; 
  }
  
  if (estado == AGUARDANDO_FRENTISTA) {
    if (tag.tipo == TAG_FRENTISTA) { 
      mostrarBoasVindasOnline(tag.nome);
      sessao.frentistaTag = uid; sessao.liberarSemKm = false; estado = AGUARDANDO_VEICULO; mostrarTela("Aproxime cracha", "Veiculo"); return; 
    }
    if (tag.tipo == TAG_VEICULO) { mostrarTela("Tag de veiculo", "use frentista"); delay(1500); mostrarTela("Aproxime cracha", "frentista"); } else { mostrarCartaoNaoAutorizado(uid); } return;
  }
  
  if (estado == AGUARDANDO_VEICULO) {
    if (tag.tipo == TAG_VEICULO || (sessao.liberarSemKm && tag.tipo == TAG_NAO_ENCONTRADA)) {
      sessao.veiculoTag = uid;
      sessao.veiculoPlaca = tag.placa;
      sessao.kmMinimoVeiculo = tag.kmAtual;
      sessao.temKmMinimoVeiculo = tag.temKmAtual;
      mostrarPlacaVeiculo(tag.placa);
      if (sessao.liberarSemKm) { sessao.kmRegistrado = 0; sessao.kmInformado = false; iniciarAbastecimento(); return; }
      pedirKm();
      return;
    }
    if (tag.tipo == TAG_ADM || tag.tipo == TAG_FRENTISTA) { mostrarTela("Use cracha", "Veiculo"); delay(1500); mostrarTela("Aproxime cracha", "Veiculo"); } else { mostrarCartaoNaoAutorizado(uid); } return;
  }
}

void atualizarTelaAbastecendo() {
  if (estado != ABASTECENDO) return;

  uint32_t pulsos = obterPulsos(); 
  if (pulsos != ultimoPulsoObservado) { ultimoPulsoObservado = pulsos; ultimoFluxoMs = millis(); if (millis() - ultimoLogFluxoMs >= INTERVALO_LOG_FLUXO_MS) { ultimoLogFluxoMs = millis(); } }
  if (!telaCartaoNaoAutorizadoAtiva && millis() - ultimaTelaLitrosMs >= 500) { ultimaTelaLitrosMs = millis(); mostrarLinha(1, formatarMostradorAtual() + " L"); }
  
  // TIMEOUT DE 15 SEGUNDOS INDEPENDENTE DE TER COMEÇADO A SAIR COMBUSTÍVEL OU NÃO
  if (millis() - ultimoFluxoMs >= TEMPO_SEM_FLUXO_FINALIZAR_MS) { processarFinalizacao(); }
}

void setup() {
  // Garante rele da bomba desligado IMEDIATAMENTE ao energizar ou reiniciar apos OTA (ESP32 Core 3.x)
  pinMode(PINO_RELE_BOMBA, INPUT_PULLUP);
  digitalWrite(PINO_RELE_BOMBA, !RELE_ATIVO);
  pinMode(PINO_RELE_BOMBA, OUTPUT);
  digitalWrite(PINO_RELE_BOMBA, !RELE_ATIVO);

  Serial.begin(115200); delay(300);

  atualizarMacEsp32(); 
  imprimirSerialDevagar("MAC: " + macEsp32 + " | ID: " + dispositivoIdPadraoAtual() + " | FW: " + VERSAO_FIRMWARE + " | RELE: GPIO " + String(PINO_RELE_BOMBA));
  
  Wire.begin(PINO_LCD_SDA, PINO_LCD_SCL); 
  
  if (!rtc.begin()) {
    imprimirSerialDevagar("RTC nao encontrado!");
    rtcEncontrado = false;
  } else {
    rtcEncontrado = true;
    imprimirSerialDevagar("RTC Iniciado com sucesso.");
  }
  
  lcd.init(); lcd.createChar(LCD_CHAR_WIFI, ICONE_WIFI); lcd.createChar(LCD_CHAR_WIFI_FRACO, ICONE_WIFI_FRACO); lcd.backlight();
  mostrarTela("Sistema", "iniciando...");

  if (!LittleFS.begin(true)) { mostrarTela("Erro LittleFS", "verifique ESP"); delay(3000); }
  limparMemoriaQuandoFirmwareMudar(); carregarAdmLocalNvs(); garantirFilaJson();
  imprimirSerialDevagar("FILA OFFLINE PENDENTE: " + String(contarPendenciasNaFila()) + " abastecimento(s)");
  SPI.begin(PINO_RFID_SCK, PINO_RFID_MISO, PINO_RFID_MOSI, PINO_RFID_SS); rfid.PCD_Init();
  byte verRfid = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  imprimirSerialDevagar("RFID MFRC522 VersionReg: 0x" + String(verRfid, HEX));
  if (verRfid == 0x00 || verRfid == 0xFF) {
    imprimirSerialDevagar("ALERTA: RFID nao respondeu na SPI! Verifique 3.3V e fios (SS=15,SCK=14,MOSI=13,MISO=12,RST=2).");
  }
  configurarTeclado(); pinMode(PINO_FLUXO, INPUT_PULLUP);
  
  attachInterrupt(digitalPinToInterrupt(PINO_FLUXO), isrSensorFluxo, CHANGE);
  
  desligarBomba();

  bool temWifiSalvo = carregarConfigNvs();
  if (!temWifiSalvo) { config.configurado = false; config.apiBaseUrl = normalizarApiBase(API_BASE_PADRAO); config.dispositivoId = dispositivoIdPadraoAtual(); pularTentativaWifiInicial = true; } 
  else { 
    String identificadorEsperado = dispositivoIdPadraoAtual(); 
    bool identificadorValido = config.dispositivoId == identificadorEsperado;
    if (config.dispositivoId.length() == 0 || config.dispositivoId == "BOMBA_GASOLINA_01" || config.dispositivoId == "ESP32:SEM_MAC" || !identificadorValido) { 
      config.dispositivoId = identificadorEsperado; 
      salvarConfigNvs(config); 
    } 
  }

  iniciarModoConfiguracao(); iniciarWifi();

  if (WiFi.status() == WL_CONNECTED) {
    if (filaTemPendencias()) {
      mostrarTela("Sincronizando", "enviando fila...");
      sincronizarFilaPendentes(true);
    }
    mostrarTela("Buscando update", "de tags...");
    if (sincronizarBlocklist()) { mostrarTela("Tags atualizadas", "com sucesso!"); delay(1500); } else { mostrarTela("Falha no update", "usando salvas"); delay(1500); }
    enviarHeartbeat(); ultimoHeartbeatMs = millis();
  } else { if (!tagsLocaisDisponiveis()) { mostrarTela("Sem tags salvas!", "Conecte no WiFi"); delay(2000); } }

  // Confirma firmware como valido para o bootloader OTA (cancela rollback automatico)
  confirmarFirmwareOtaSeEstavel();

  // Verifica apenas ao ligar se ha atualizacao com "forcar": true no site/GitHub
  if (WiFi.status() == WL_CONNECTED) {
    checarManifestoGithubOta(true);
    processarOtaRemotoPendente();
  }

  voltarParaInicio();
}

void loop() {
  if (otaEmAndamento) {
    processarPortalWifi();
    processarArduinoOta();
    return;
  }

  mostrarIdentificadorSerialPorUmMinuto();
  processarTecladoAtalhoOta();
  processarTecladoKm(); processarTecladoCancelamento(); atualizarTelaAbastecendo(); processarTelaCartaoNaoAutorizado(); processarStatusSerial();

  String uid = lerUidRfid();
  if (uid.length() > 0) { imprimirSerialDevagar("TAG LIDA: " + uid); processarCartao(uid); }
  verificarSaudeRfid();

  processarPortalWifi();
  processarArduinoOta();
  manterWifi();
  atualizarStatusInternetLcd(false);
  sincronizarFilaPendentes();
  verificarSyncBlocklist();
  verificarHeartbeat();
  processarOtaRemotoPendente();
}

// --- FIM DO CÓDIGO ---
