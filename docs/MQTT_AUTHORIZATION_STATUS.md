# MQTT authorization status

The initial Phase 2.1 review covered only Flutter. The repository now includes
Main Controller firmware and Worker code for issuing per-controller EMQX
credentials and House-scoped ACL rules. The live broker configuration and
authorization chain have not been accessed or verified, so deployed enforcement
remains unconfirmed.

## Flutter credentials and topics

`lib/core/mqtt_config.dart` reads `MQTT_USERNAME` and `MQTT_PASSWORD` from
Flutter compile-time definitions (along with host, port and client ID). These
values are supplied to the MQTT client at runtime. Any values embedded through
`--dart-define` are recoverable from a distributed application and must not be
treated as durable secrets. This report does not print configured values.

`lib/services/mqtt_service.dart` authenticates with those shared configured
credentials. It constructs command and event topics using the existing
`smartassist/{houseId}/{nodeId}/cmd` and
`smartassist/{houseId}/{nodeId}/events` format. Flutter code selecting a
House-scoped topic is not itself a broker authorization boundary.

## Main ESP32 and broker status

The firmware obtains a per-controller MQTT identity from the Worker after
authenticated House enrollment. The Worker uses the EMQX Dedicated v5
management API to create or update that user, replace its username rules with
the controller's House topics and a deny-all tail, and delete the user and ACL
on unpair. API failures fail closed and failed revocation is retried by Cron.
These controls require the target EMQX password authenticator and built-in
authorization source to be configured correctly. No active deployment has been
checked, and topic permissions must be verified against the actual broker.

## Pending member access and required enforcement

The app now directs unapproved members to the pending-approval screen, suppresses
PIR event subscription for them, and prevents MQTT device commands through the
Flutter device provider. This is a client-side guard. Anyone holding the shared
broker credentials can bypass the app, so the broker must deny device command
publishes independently.

Before production provisioning, configure the Worker secrets, restricted
Deployment API key, password authenticator, and built-in authorization ordering
described in `SOFTAP_PROVISIONING.md`. Ensure no earlier authorization source
can allow access before the per-user deny rule is evaluated. The EMQX management
credentials and HMAC derivation seed stay in Worker secrets; they are never
provided to Flutter or ESP32. App Check can be defense in depth but cannot
replace broker-side authorization.

Join-code attempts also need server-side rate limits and abuse monitoring.
Reliable enforcement requires an operational rate-limiting store or gateway;
this repository does not implement one.
