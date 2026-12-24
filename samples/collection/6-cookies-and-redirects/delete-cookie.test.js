// /cookies/delete expires the cookie, then redirects to /cookies.
test("the cookie is gone", () => {
  expect(res.status).toBe(200);
  expect(res.json().cookies.flavour).toBeUndefined();
});
