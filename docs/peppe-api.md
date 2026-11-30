# Le API HTTP di Peppe

Questo documento è per chi scrive l'app o un altro client che parla con P.e.p.p.e. Elenca tutti i
comandi HTTP che il robot accetta, divisi per server.

| Server | Indirizzo | Quando c'è |
| --- | --- | --- |
| [Server di Peppe](#server-di-peppe-porta-8080) | `http://<ip>:8080` | Quando Peppe è collegato a una rete Wi-Fi |
| [Configurazione Wi-Fi](#configurazione-wi-fi-1921684-1) | `http://192.168.4.1` | Solo in modalità configurazione, col telefono sull'hotspot di Peppe |
| [WebUI dei movimenti](#webui-dei-movimenti-porta-80) | `http://<ip>` | Quando Peppe è collegato a una rete Wi-Fi |

## Server di Peppe (porta 8080)

È definito in [esp_hi.cc](../main/boards/espressif/esp-hi/esp_hi.cc). Parte circa 5 secondi dopo
che Peppe si è collegato al Wi-Fi.

### Regole comuni

- **I parametri vanno nella query** (`?chiave=valore`). Il corpo delle `POST` è vuoto, tranne per
  `/speak`. I testi vanno codificati per l'URL: per esempio uno spazio diventa `%20`.
- **Le risposte sono in JSON.** Se un valore manca o è fuori dall'intervallo, la risposta è `400`
  `{"ok":false,"error":"value"}` e non cambia niente.
- **Le impostazioni restano salvate** anche dopo lo spegnimento.
- **Il server accetta al massimo 2 connessioni insieme.** Meglio non lanciare tante richieste in
  parallelo.
- **I comandi che cancellano dati chiedono il MAC del robot**: `/wifi/delete`, `/reset` e
  `/reset/activation`. Il MAC è quello di `GET /version` e si scrive con o senza i due punti,
  maiuscolo o minuscolo. Il server non ha password: così un comando pensato per un altro robot
  sulla stessa rete non può cancellare questo. Se il MAC è sbagliato o manca, la risposta è `403`
  `{"ok":false,"error":"mac"}` e non viene toccato niente.

### Riepilogo

| Comando | Cosa fa | Riavvia | MAC |
| --- | --- | :---: | :---: |
| [`GET /version`](#get-version) | Versione del firmware e MAC | | |
| [`GET /display`](#display) | Orientamento dello schermo | | |
| [`POST /display?flip=0\|1`](#display) | Ruota lo schermo di 180° | sì | |
| [`GET /led`](#led) | Stato dell'effetto scanner dei LED | | |
| [`POST /led?scanner=0\|1`](#led) | Accende o spegne l'effetto scanner | | |
| [`GET /volume`](#volume) | Volume dell'altoparlante | | |
| [`POST /volume?value=0..100`](#volume) | Cambia il volume | | |
| [`GET /clock`](#clock) | Stato e stile della modalità orologio | | |
| [`POST /clock?on=0\|1&style=1..4`](#clock) | Accende o spegne l'orologio, sceglie lo stile | | |
| [`GET /problem`](#problem) | Ultimo problema di connessione | | |
| [`POST /problem?clear=1`](#problem) | Dimentica l'ultimo problema | | |
| [`GET /wifi`](#wifi) | Reti salvate e rete in uso | | |
| [`POST /wifi/delete?ssid=…&mac=…`](#wifi) | Dimentica una rete | | sì |
| [`POST /reset?what=wifi&mac=…`](#reset) | Dimentica tutte le reti | sì | sì |
| [`POST /reset?what=all&mac=…`](#reset) | Cancella tutto tranne attivazione e rotazione | sì | sì |
| [`POST /reset/activation?mac=…`](#reset) | Cancella solo l'attivazione | sì | sì |
| [`GET /log`](#get-log) | Ultimi 4 kB di log | | |
| [`POST /speak/begin`](#speak) | Apre la conversazione col server | | |
| [`POST /speak`](#speak) | Fa dire a Peppe una frase (audio Opus) | | |

Quando un comando riavvia Peppe, la risposta arriva prima del riavvio. Poi il robot resta
irraggiungibile per qualche secondo.

### GET /version

```json
{"version":"1.0.2","mac":"9c:cc:01:b3:6e:c0"}
```

`version` è la versione del firmware: l'app la confronta con l'ultima pubblicata sul portale. Il
MAC è quello del Wi-Fi, lo stesso che il robot usa come `Device-Id` verso il server XiaoZhi.

### Display

- `GET /display` risponde per esempio `{"flip":false,"gap_x":0,"gap_y":24}`.
- `POST /display?flip=1` ruota lo schermo di 180°, per i robot con il display montato capovolto.
  `flip=0` lo rimette com'era. Risponde con l'orientamento nuovo, poi Peppe si riavvia per
  applicarlo.

I parametri facoltativi `gap_x` e `gap_y` (da 0 a 80) spostano la finestra di 160×80 nella memoria
del display, se dopo la rotazione l'immagine non è allineata. I parametri omessi restano come sono.

### LED

- `GET /led` risponde per esempio `{"scanner":true}`.
- `POST /led?scanner=1` accende l'effetto scanner della striscia LED sopra lo schermo: una luce che
  va avanti e indietro, rossa mentre Peppe ascolta e verde mentre risponde. `scanner=0` lo spegne.
  Vale subito. Di serie è acceso.

### Volume

- `GET /volume` risponde per esempio `{"volume":70}`.
- `POST /volume?value=70` cambia il volume (da 0 a 100), come quando lo chiedi a voce. Vale subito
  e risponde con il valore nuovo.

### Clock

- `GET /clock` risponde per esempio `{"on":false,"style":3}`.
- `POST /clock?on=1&style=3` accende (`on=1`) o spegne (`on=0`) la modalità orologio, sceglie lo
  stile, o fa tutte e due le cose. Basta uno dei due parametri.

Fa lo stesso della pressione di 3 secondi su BOOT. Se Peppe è a riposo lo schermo cambia subito,
altrimenti appena torna a riposo.

| `style` | Stile |
| --- | --- |
| 1 | Classico: ora bianca, data grigia su nero |
| 2 | LED rosso: cifre a 7 segmenti e data completa |
| 3 | Colorato: ore arancioni, minuti azzurri, giorno in un'etichetta gialla (di serie) |
| 4 | Calendario: foglio del calendario a sinistra, ora e anno a destra |

Vedi anche [Modalità orologio](../README.md#modalità-orologio).

### Problem

- `GET /problem` restituisce l'ultimo problema incontrato, salvato anche dopo lo spegnimento:

  ```json
  {"boot":14,"problem":{"boot":12,"time":"29/11 18:42","text":"Wi-Fi NovoMobile: password errata? (codice 15, segnale -60 dBm)"}}
  ```

  Il `boot` esterno conta le accensioni; quello dentro `problem` è l'accensione in cui è successo.
  Se sono uguali, il problema è di questa sessione. `time` è l'ora di Roma, vuota se in quel
  momento non era nota. `problem` è `null` se non c'è niente di salvato.
- `POST /problem?clear=1` dimentica l'ultimo problema e risponde come `GET /problem`.

Vedi anche [Se Peppe non si collega](../README.md#se-peppe-non-si-collega).

### Wi-Fi

- `GET /wifi` elenca le reti salvate (al massimo 10) e quella in uso. Le password non vengono mai
  inviate.

  ```json
  {"current":"NovoMobile","networks":["NovoMobile","Casa","Scuola"]}
  ```

  La prima rete dell'elenco è l'ultima aggiunta. All'accensione però Peppe si collega a quella col
  segnale più forte, non alla prima.
- `POST /wifi/delete?ssid=Scuola&mac=…` dimentica una sola rete. Se è la rete in uso, Peppe resta
  collegato fino alla prossima accensione. Risponde con l'elenco aggiornato, oppure `404`
  `{"ok":false,"error":"ssid"}` se la rete non c'è.

### Reset

Tutti rispondono `{"ok":true,"restart":true}` e riavviano Peppe dopo circa un secondo.

| Comando | Cancella | Conserva |
| --- | --- | --- |
| `POST /reset?what=wifi&mac=…` | Tutte le reti salvate | Tutto il resto |
| `POST /reset?what=all&mac=…` | Reti, volume, scanner, orologio, ultimo problema, contatore delle accensioni | Attivazione su xiaozhi.me, rotazione dello schermo |
| `POST /reset/activation?mac=…` | Attivazione: l'identificativo del robot (`Client-Id`) e i dati di connessione dati dal server | Reti e impostazioni |

- Con `what=wifi` e `what=all`, Peppe si riaccende in configurazione Wi-Fi. `what` con un altro
  valore risponde `400` `{"ok":false,"error":"what"}`.
- Dopo `/reset/activation` Peppe si presenta al server con un identificativo nuovo. Il server
  riconosce il robot anche dal MAC, che non cambia. Per togliere davvero Peppe da un account va
  eliminato anche dalla console di xiaozhi.me.

### GET /log

Restituisce gli ultimi 4 kB di log come testo semplice. Con il corpo montato l'USB è occupata dai
servo e la console seriale è disattivata: questo è l'unico modo di vedere cosa succede.

### Speak

Servono a far dire a Peppe una frase scritta nell'app. L'app trasforma il testo in audio e lo manda
all'assistente **al posto del microfono**, come una frase detta tenendo premuto il tasto.

- `POST /speak/begin` apre la conversazione col server e risponde solo quando il server è in
  ascolto. Corpo vuoto.
- `POST /speak` riceve l'audio e lo inoltra all'assistente.

Il corpo di `/speak` è una sequenza di pacchetti Opus (16 kHz, mono). Ogni pacchetto è preceduto
dalla sua lunghezza su due byte big-endian. Parametri facoltativi nella query:

| Parametro | Significato | Predefinito |
| --- | --- | --- |
| `fd` | Durata di ogni pacchetto in ms | 60 |
| `sr` | Frequenza di campionamento in Hz | 16000 |
| `pace` | Pausa in ms fra un pacchetto e l'altro | `fd / 2` |

Tutti e due rispondono `409` se Peppe non è a riposo, e `504` se non riesce ad aprire la
conversazione col server.

Tre cose da sapere prima di scrivere un client:

- **Il testo scritto non è un'alternativa.** Il protocollo ha un messaggio di testo
  (`listen`/`detect`), ma il server lo accetta solo come parola di risveglio e rifiuta tutto ciò che
  supera una trentina di caratteri. Per questo la frase viaggia come audio.
- **Prima `/speak/begin`, poi `/speak`.** Il C3 ha pochissimi buffer di ricezione Wi-Fi. Se l'audio
  arriva mentre Peppe sta ancora aprendo la conversazione, i dati non letti li tengono occupati, la
  risposta del server non riesce più a entrare e la richiesta finisce in timeout. Chiamando prima
  `/speak/begin` e aspettandone la risposta il problema non si presenta. Mandare tutto a `/speak` in
  un colpo solo funziona in modo affidabile solo a conversazione già aperta.
- **L'audio va inviato a ritmo**, circa al doppio della velocità del parlato: un pacchetto da 60 ms
  ogni 30 ms. Dopo `/speak/begin`, se per dieci secondi non arriva nessun pacchetto, Peppe chiude
  la conversazione da solo.

## Configurazione Wi-Fi (192.168.4.1)

Peppe entra in configurazione alla prima accensione, quando nessuna rete salvata è raggiungibile, o
se premi BOOT durante l'avvio. Crea un hotspot: il telefono ci si collega e parla con
`http://192.168.4.1`. Questi comandi vengono dal componente `78/esp-wifi-connect`, non dal codice di
Peppe.

| Comando | Cosa fa |
| --- | --- |
| `GET /scan` | Reti visibili, con `ssid`, `rssi` (segnale in dBm) e `authmode` |
| `POST /submit` | Corpo JSON `{"ssid":"…","password":"…"}`. Prova la rete e, se la password è giusta, la salva. Risponde `{"success":true}` oppure `{"success":false,"error":"…"}` |
| `GET /saved/list` | Reti salvate, per esempio `["Casa","Scuola"]` |
| `GET /saved/delete?index=N` | Dimentica la rete in posizione N (da 0) |
| `GET /saved/set_default?index=N` | Sposta la rete N in cima all'elenco |
| `POST /exit` | Esce dalla configurazione senza riavviare e si collega alle reti salvate |
| `GET /advanced/config`, `POST /advanced/submit` | Impostazioni avanzate (URL OTA, potenza di trasmissione…) |

Dopo un `/submit` riuscito Peppe si riavvia da solo dopo circa 3 secondi e si collega. Succede
anche quando aveva già altre reti salvate. Non serve chiamare `/exit`, e non serve internet: basta
che la password sia giusta.

## WebUI dei movimenti (porta 80)

È la pagina per pilotare le zampe dal telefono: si apre da browser su `http://<ip>`. Appartiene al
componente `servo_dog_ctrl`, non al codice di Peppe. I comandi che la pagina usa (`/control`,
`/adjust`, `/start_calibration`, `/exit_calibration`) non sono pensati per essere chiamati
dall'app.
