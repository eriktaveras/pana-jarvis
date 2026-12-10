# Prompts para construirlo y adaptarlo

Estos son los pedidos con los que se fue armando el proyecto, en el orden en que pasaron, reescritos para que se entiendan sin el resto de la conversación. Sirven con Codex, Claude Code o cualquier asistente de código que pueda leer el repo, compilar y usar el puerto serie.

Cómo usarlos:

1. Abre el asistente en la carpeta del repo. `AGENTS.md` ya le cuenta cómo está organizado.
2. Da un prompt cada vez y deja que compile, grabe y saque una captura antes de pasar al siguiente.
3. Termina cada uno con la coletilla de la sección [Aprender mientras lo construyes](#aprender-mientras-lo-construyes).

Los prompts dicen qué quieres, no cómo hacerlo. Lo que más ayuda es contarle lo que ves tú en la placa: el asistente lee el puerto serie y las capturas del lienzo, pero no ve el cristal.

## 0 · Antes de tocar nada

> Tengo conectada por USB una placa ESP32. Antes de grabar nada, identifica cuál es (chip, MAC, tamaño de flash), dime qué firmware trae y haz una copia completa de la flash en una carpeta de respaldos. No grabes hasta que la copia esté comprobada.

Si algo sale mal, esa copia es lo que te devuelve la placa a como venía.

## 1 · Que la placa arranque con este firmware

> Adapta este firmware a mi placa [modelo]. Busca el paquete oficial del fabricante para sacar los pines, la secuencia de arranque de la pantalla y el chip de energía. Añade la placa en `board.h`, crea su archivo de arranque y un entorno en `platformio.ini`. Compila, graba y enséñame una captura de la pantalla.

## 2 · WiFi y conexión con el servidor

> Conecta la placa a mi WiFi y al servidor de `server/` que corre en [IP]. Quiero ver en la pantalla si está conectada, y que se reconecte sola si se cae. Si el WiFi falla, que abra un portal para configurarlo desde el móvil.

## 3 · Voz: capturar, enviar y reproducir

> Quiero hablarle manteniendo pulsado. Captura el micrófono mientras mantengo el dedo sobre la cara, envía el audio al servidor al soltar y reproduce la respuesta por el altavoz. Pon un pitido al empezar y otro al terminar para saber que me oyó.

> Estoy pulsando el botón físico de la placa y no hace nada. Averigua a dónde va conectado y haz que sirva para hablar: mantener para hablar, un clic para callarlo mientras habla y un clic en reposo para cambiar de página.

En esta placa el botón no va a ningún GPIO: es la tecla del chip de energía y se lee por I2C. El asistente lo encontró sondeando los pines mientras se pulsaba.

## 4 · Que el agente haga el trabajo de verdad

> Le pedí que revisara el correo y no fue diligente: me devolvió la pregunta en vez de hacerlo. Quiero que lo que diga por voz lo resuelva mi agente completo, con sus herramientas, aunque tarde más. Que haga el trabajo antes de contestar y que no diga que hizo algo que no hizo.

## 5 · La interfaz

> Analiza las pantallas y las animaciones mientras el agente trabaja y dime cómo mejorarlas. No es intuitivo cuándo está escuchando ni cómo se cambia de página, y la animación que gira en el borde se ve mal.

> Quiero que la boca se mueva solo cuando hay voz.

> Cuando la respuesta traiga un dato importante, que aparezca un popup con algo relacionado con ese dato. Y necesito algo en la interfaz que indique que hay avisos sin ver.

> Añade tres páginas: el estado de mi homelab, las tareas que el agente tiene en curso y unos ajustes completos (volumen, brillo, tiempo de reposo y apagar).

## 6 · Batería

> Diseña un modo de reposo que ahorre batería. Quiero que siga pudiendo avisarme y que despierte al tocarla, al moverla o con el botón.

## 7 · Fuera de casa

> Así todo depende de mi WiFi de casa. Integra TailTiny para que la placa entre a mi red de Tailscale y pueda hablar con el servidor desde otras redes. Pon un interruptor en ajustes y enséñame por dónde está conectada.

> Tailscale conecta pero la placa no llega al servidor. Arréglalo.

Esto último llevó tres arreglos: la placa se quedaba sin memoria, el saludo con el servidor se intentaba una sola vez y la librería renegociaba con todos los equipos de la red cada pocos segundos.

## 8 · Optimizar

> ¿Qué quitamos para optimizar? Dime qué pesa más en memoria y en batería y qué aporta menos.

> ¿Podemos subir los cuadros por segundo? Mide primero cuánto cuesta cada cuadro y dónde se va el tiempo.

## Adaptarlo a lo tuyo

> Cambia el personaje por [tu idea]. Genera los sprites con `tools/make_avatar.py` y comprueba que caben en la partición.

> Pon la interfaz en [tus colores] y la hora más grande en el reposo.

> Añade a la página del homelab [el dato que quieras ver], con su dato en el servidor y su fila en la placa. Vigila que el mensaje no pase de 15 KB.

> Cambia la voz por [otra voz de Piper o de Kokoro] y añade al diccionario fonético las siglas que yo uso.

> Adapta el firmware a mi placa [modelo], que tiene [pantalla, micrófono, altavoz]. Empieza por el prompt 0.

## Aprender mientras lo construyes

Añade esto al final de cualquier prompt:

> Cuando termines, explícame el cambio como si yo estuviera aprendiendo: qué archivos tocaste, qué hace cada parte nueva, por qué lo resolviste así y cómo puedo comprobarlo yo en la placa. Si descartaste otra forma de hacerlo, dime cuál y por qué.

Y cuando algo falle:

> No lo arregles todavía. Primero enséñame cómo averiguaste qué estaba fallando y qué medirías tú para confirmarlo.

## Lo que el asistente no puede hacer por ti

- **Ver el cristal.** Las capturas salen del lienzo interno. Si la imagen sale descentrada, con colores raros o con tirones, se lo tienes que contar.
- **Oír.** Sabe que salió audio, no cómo suena.
- **Tus claves.** La clave de Tailscale y la del agente las generas tú y se guardan en la placa o en un archivo local, nunca en el repo.
