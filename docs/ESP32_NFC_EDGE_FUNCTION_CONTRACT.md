# Document retiré : le terminal SMART SCHOOL utilise l’empreinte AS608

Ce fichier décrivait un ancien projet NFC avec `card_uid` et `X-Device-Token`. Il ne correspond plus au firmware TCSF1 ni à l’Edge Function actuelle.

Le contrat courant est documenté dans [SMART_SCHOOL_DEVICE_API.md](SMART_SCHOOL_DEVICE_API.md). Le terminal appelle `POST /functions/v1/device-attendance` avec un compte Auth dédié, un `template_id`, un UUID d’événement, un horodatage UTC et une `configuration_version` fournie par le serveur.

Les sections NFC historiques ne sont pas une spécification déployable. Ne les utilisez pas pour configurer un appareil.
