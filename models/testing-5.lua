local apteryx = require('apteryx')

local function add_user(input)
    if input.name == nil or input.age == nil then
        return false, "name and age are required"
    end
    if input.name == "root" then
        return false, { code = "reserved" }
    end
    if input.name == "admin" then
        return false, { code = "reserved" }, nil, "admin is reserved"
    end
    if apteryx.get("/t5/users/" .. input.name) then
        return false, { code = "exists", message = "user exists" }, 409, "user exists"
    end
    apteryx.set("/t5/users/" .. input.name, input.age)
    return true
end

local function get_user(input, _, method)
    local age = input.name and apteryx.get("/t5/users/" .. input.name)
    if age == nil then
        return false, { code = "not-found" }, 404
    end
    local tag = apteryx.get("/t5/tags/" .. input.name)
    return { name = input.name, age = age, method = method, tags = tag and { tag } or nil }
end

local function set_age(input, path)
    local name = path:match("^/t5:test/people/([^/]+)/set%-age$")
    apteryx.set("/t5:test/people/" .. name .. "/age", input.age)
    return true
end

local function list_tags()
    local tags = {}
    for _, tag in pairs(apteryx.get_tree("/t5/tags") or {}) do
        tags[#tags + 1] = tag
    end
    table.sort(tags)
    return { tags = tags }
end

local function tag_users(input)
    if type(input.names) ~= "table" or input.tag == nil then
        return false, "names and tag are required"
    end
    for _, name in pairs(input.names) do
        apteryx.set("/t5/tags/" .. name, input.tag)
    end
    return true
end

return {
    { path="/operations/t5:add-user", methods={"POST"}, handler=add_user,
      bindings={
          { method="POST", url="/api/test5/users", body="*" },
          { method="PUT", url="/api/test5/users/{name}/age", body="age" },
      } },
    { path="/operations/t5:get-user", methods={"POST"}, handler=get_user,
      bindings={
          { method="GET", url="/api/test5/users/{name}" },
          { method="GET", url="/api/test5/users/me" },
          { method="GET", url="/api/test5/users/{name}/age", output="age" },
          { method="GET", url="/api/test5/users/{name}/tags", output="tags" },
          { method="GET", url="/api/test5/users/{name}/message", output="message" },
          -- Invalid: {nobody} is not in the URL
          { method="GET", url="/api/test5/bad/{x}", keys={"nobody"} },
      } },
    { path="/t5:test/people/*/set-age", methods={"POST"}, handler=set_age,
      bindings={
          { method="POST", url="/api/test5/people/{name}/age", body="age", keys={"name"} },
      } },
    { path="/operations/t5:list-tags", methods={"POST"}, handler=list_tags,
      bindings={
          { method="GET", url="/api/test5/tags", output="tags" },
          { method="GET", url="/api/test5/tags/all", output="*" },
      } },
    { path="/operations/t5:tag-users", methods={"POST"}, handler=tag_users,
      bindings={
          { method="PUT", url="/api/test5/users/{names}/tag", body="tag" },
          { method="POST", url="/api/test5/tags", body="*" },
          -- Already bound to get-user (the field's name aside): not added
          { method="GET", url="/api/test5/users/{names}" },
      } },
}
