// /cookies/set answers 302 with Set-Cookie, then the redirect lands on /cookies, which shows the
// cookies the app sent. The cookie is kept in this collection's cookie jar (Tools › Cookies…).
test("the redirect was followed", () => {
  expect(res.status).toBe(200);
});
test("the new cookie came back", () => {
  expect(res.json().cookies.flavour).toBe("chocolate");
});
