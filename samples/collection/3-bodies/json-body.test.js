// A JSON body. Ctrl+Shift+F in the body editor (or Format) pretty-prints it.
test("the mock parsed the JSON", () => {
  const body = res.json().json;
  expect(body.name).toBe("Rex");
  expect(body.tags).toEqual(["dog", "good boy"]);
  expect(body.age).toBe(3);
});
test("sent as application/json", () => {
  expect(res.json().headers["content-type"]).toBe("application/json");
});
