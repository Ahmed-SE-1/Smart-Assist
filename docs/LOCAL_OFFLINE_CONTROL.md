# Local and Offline Control Status

See [LOCAL_REMOTE_CONTROL.md](LOCAL_REMOTE_CONTROL.md) for the implemented
authenticated Worker command flow, the local control blocker, and acknowledgement
limitations.

Local Flutter-to-controller control is not available. The provisioning SoftAP
is limited to provisioning, and the existing BLE pairing characteristic is not
an encrypted or authenticated channel suitable for sending a long-lived control
credential. The app must not expose its setup password or the controller's
MQTT password as a workaround.

The remote command route validates approved House access and the stored
device/room/node mapping before Worker-to-EMQX publish. Its `queued` result is
not a physical relay acknowledgement. The Main Controller currently has no
correlated Node relay-state acknowledgement, and the repository contains no
Node firmware. Hardware actuation and offline phone control remain unverified.
