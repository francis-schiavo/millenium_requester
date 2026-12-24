// POST a JSON body to /anything, which echoes the request back as JSON.
test("the mock saw a POST", () => {
  expect(res.status).toBe(200);
  expect(res.json().method).toBe("POST");
});
test("the body arrived as JSON", () => {
  expect(res.json().json).toEqual({ name: "Rex", tag: "dog" });
});
