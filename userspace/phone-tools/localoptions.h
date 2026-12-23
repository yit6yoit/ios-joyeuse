/* dropbear for the USB cable's network: root logs in with a key, never with a password. */
#define DROPBEAR_SVR_PASSWORD_AUTH 0
#define DROPBEAR_SVR_PAM_AUTH 0
#define DROPBEAR_CLI_PASSWORD_AUTH 0
#define DROPBEAR_X11FWD 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_CLI_AGENTFWD 0
#define DEFAULT_PATH "/var/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
#define DEFAULT_ROOT_PATH "/var/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
#define DSS_PRIV_FILENAME "/private/etc/dropbear/dss"
#define RSA_PRIV_FILENAME "/private/etc/dropbear/rsa"
#define ECDSA_PRIV_FILENAME "/private/etc/dropbear/ecdsa"
#define ED25519_PRIV_FILENAME "/private/etc/dropbear/ed25519"
