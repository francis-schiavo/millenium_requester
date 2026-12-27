# Run Folder and Run Collection

Sending requests one by one is fine while you build them. To check that a whole API still works,
run a folder or the whole collection: the app sends every request in it, one after the other, runs
their scripts and lists what passed. This chapter shows how.

## Start a run

Right-click a folder in the tree and choose **Run Folder...**, or right-click the collection and
choose **Run Collection...**. Both are also in the **Collection** menu (**Run Collection...** runs
the collection of the selected item).

A window opens and the run starts at once. Its title names what runs and the environment it uses,
for example `Run: Pets — dev` (or `Run: Pets — No environment`).

## The order

Requests are sent in the order the tree shows them, from top to bottom: when a folder holds a
sub-folder, the sub-folder's requests come where the sub-folder is listed. Only one request is in
flight at a time; the next one starts when the previous one has finished.

Moving or renaming a folder or request while a run is going does not stop it. The run keeps its
order, and a request that has not been sent yet is sent from its new place, with its new folder's
auth, options and scripts.

Each request is sent as Send would send it: with its folder and collection auth, options and
scripts (collection first, then the folders, then the request), including edits that are not
saved yet.

## Values flow from one request to the next

The run uses the environment and the cookie jar that are active when it starts; switching the
environment during a run does not change it. After each request, the variables its scripts set and
the cookies it received are kept, so the next request sees them. This is how a login request at the
top of a folder can hand its token to the requests below it (see
[Chain a token to the next request](06-scripting-tutorial.md#chain-a-token-to-the-next-request)).

## Read the results

Each request is one row: `METHOD  name`, the **Status** (`Waiting`, `Running`, then for example
`200 OK`), the **Time**, the **Tests** passed out of the total (`2/3`) and a **Message**. Each test
is a child row with `✓` or `✗` and its failure message; a request with a failed test is expanded,
so failures are easy to spot.

When a request with OAuth 2.0 auth needed a new access token, hovering over its row says so:
`Fetched a new access token` or `Refreshed the access token`.

A request that cannot be sent (a server that cannot be reached, an unresolved variable, a
pre-request script error) shows `Error` and the message. Errors do not stop the run: the next
request goes on.

The line below the list sums up the run, for example
`3 requests, 5/6 tests passed, 1 error`.

## Stop and run again

- **Stop** cancels the request in flight (its row shows `Cancelled`) and marks the rest
  `Not run`. Variables set by the requests that finished are kept.
- **Run Again** starts the same run over, with the environment that is active now.
- **Close** closes the window; a run in progress stops.

Each collection has one run window. Choosing **Run Folder...** again while it is idle runs the new
folder in the same window; while it runs, the window just comes to the front.

## What a run does not do

- Runs are not recorded in **View › History**.
- A run never asks you to log in: an OAuth 2.0 Authorization Code auth needs a token first (press
  **Get New Access Token** in its Auth tab); Client Credentials fetches its token by itself. See
  [Sending](../oauth2.md#sending).
- Every rule about when scripts run is in [When scripts run](../scripting-api.md#when-scripts-run).
