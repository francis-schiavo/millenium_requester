// Query parameters: edit them in the Params tab; the URL follows. The echo lists them in "args".
test("the mock got every parameter, decoded", () => {
  const args = res.json().args;
  expect(args.species).toBe("cat");
  expect(args.limit).toBe("10");
  expect(args.q).toBe("tabby cat");
});
