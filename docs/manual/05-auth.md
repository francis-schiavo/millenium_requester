# Auth

Many APIs want to know who is calling. The **Auth** tab of a request adds the right credentials for
you: a user name and password, a token, an API key, or a token fetched with OAuth 2.0. Set it once
on the collection or a folder and every request below it uses it. This chapter explains each kind.

## Choose a kind

Open the **Auth** tab of a request, or the Auth tab of a folder's or the collection's
**Properties...** (right-click it in the tree), and pick a **Type:**

| Type | What is sent |
|---|---|
| **Inherit** | Whatever the nearest folder or the collection uses. The tab shows where it comes from, for example `Using Bearer token from Pets`, or `Nothing to inherit: no auth`. This is the default for requests and folders. |
| **No auth** | Nothing, whatever the folders say. This is the default for the collection. |
| **Basic** | **Username:** and **Password:**, sent as an `Authorization: Basic …` header. |
| **Bearer token** | **Token:**, sent as `Authorization: Bearer <token>`. |
| **API key** | **Key name:** and **Key value:**, added to a **Header** or as a **Query parameter** (**Add to:**). |
| **OAuth 2.0** | A token fetched from your provider; see [below](#oauth-20). |

Masked fields have a **Show** box to reveal what you typed.

## Keep credentials out of git

What you type in an auth field is saved in the request's or folder's file, which you commit. So
do not type a real password there: create a **secret** variable (see
[Variables and environments](04-variables-and-environments.md#keep-secrets-out-of-git)) and type
`{{api_token}}` in the field instead. Its value stays on this machine.

## OAuth 2.0

OAuth 2.0 gets an access token from your provider (Google, Microsoft, Keycloak, your own server)
and sends it with every request as `Authorization: Bearer <token>`. Set it on the collection or a
folder and leave the requests on Inherit. Two **Grant type:** values are supported:

- **Client Credentials**: a program logging in with a **Client ID:** and **Client Secret:**. Send
  fetches the token by itself; you only fill in the **Token URL:**.
- **Authorization Code (PKCE)**: you log in in your own browser. Fill in the **Auth URL:** and the
  **Token URL:**, then press **Get New Access Token**. The app opens your browser at the Auth URL
  and waits on `127.0.0.1` for the reply; when you have logged in, the token is saved and Send uses
  it, refreshing it while the provider allows.

The login opens the browser only when you press Get New Access Token, and only at an Auth URL that
starts with `http://` or `https://`. Any other Auth URL gives
`The Auth URL must start with http:// or https://` and opens nothing.

Below the fields, the token line tells you the state of the token, such as `No token` or
`Expires in 12 min`. **Clear Token** forgets it. The token itself is never shown, and scripts see
it only as `Bearer ••••••`.

Tokens are kept per collection and environment in `tokens.local.yaml` in the collection folder,
which git ignores; they never go into the collection's tracked files, the history or an export.

To try both grants without a real provider, use the mock server: its client is `mock-client`
with the secret `mock-secret`, and the sample collection has a request for each grant
([Try OAuth 2.0 with the mock](13-samples-and-mock-server.md#try-oauth-20-with-the-mock)).

Everything else (the fields, the redirect URI to register with your provider, the waiting dialog,
error messages) is in the [OAuth 2.0 reference](../oauth2.md): start with
[Setting it up](../oauth2.md#setting-it-up) and
[Registering the redirect URI](../oauth2.md#registering-the-redirect-uri-with-your-provider).
