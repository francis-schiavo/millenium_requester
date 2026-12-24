// PUT a JSON body to /anything, which echoes the request back as JSON.
test("the mock saw a PUT", () => {
  expect(res.status).toBe(200);
  expect(res.json().method).toBe("PUT");
});
test("the body arrived as JSON", () => {
  expect(res.json().json).toEqual({ name: "Rex", tag: "dog" });
});
