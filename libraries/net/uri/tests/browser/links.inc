R"links(
"/cart" | https://shop.example/cart | https://shop.example/cart
"" | https://shop.example/ | https://shop.example/
"?q=1#there" | https://shop.example/?q=1#there | https://shop.example/?q=1#there
"https://shop.example" | https://shop.example/ | https://shop.example/
"HTTPS://shop.example/a" | https://shop.example/a | https://shop.example/a
"/a/%2e%2E/b" | https://shop.example/b | https://shop.example/b
"/\\evil.example" | https://evil.example/ | -
"\\\\evil.example" | https://evil.example/ or file://evil.example/ | -
"/\t/evil.example" | https://evil.example/ | -
"/\n/evil.example" | https://evil.example/ | -
"\t//evil.example" | https://evil.example/ | -
" /cart" | https://shop.example/cart | -
"/cart " | https://shop.example/cart | -
"//evil.example" | https://evil.example/ | -
"///evil.example" | https://evil.example/ | -
"https:///evil.example" | https://evil.example/ | -
"https:/evil.example" | https://shop.example/evil.example | -
"https:evil.example" | https://shop.example/evil.example | -
"http:evil.example" | http://evil.example/ | -
"//ann:pw@shop.example/" | https://ann:pw@shop.example/ | -
"//@shop.example/" | https://shop.example/ | -
"//shop.example@evil.example/" | https://shop.example@evil.example/ | -
"//shop.example\\@evil.example/" | https://shop.example/@evil.example/ | -
"//evil.example\\@shop.example/" | https://evil.example/@shop.example/ | -
"//evil.example#@shop.example/" | https://evil.example/#@shop.example/ | -
"/.//evil.example" | https://shop.example//evil.example | https://shop.example//evil.example
"/..//evil.example" | https://shop.example//evil.example | https://shop.example//evil.example
"//SHOP.example:443/" | https://shop.example/ | https://shop.example/
"//sh%6Fp.example/" | https://shop.example/ | https://shop.example/
"//shop.example:0443/" | https://shop.example/ | https://shop.example/
"//shop.example:/" | https://shop.example/ | https://shop.example/
"//shop.example:80/" | https://shop.example:80/ | -
"//shop.example:65979/" | none | -
"//shop.example./" | https://shop.example./ | -
"//shop.example.evil.example/" | https://shop.example.evil.example/ | -
"//127.1/" | https://127.0.0.1/ | -
"http://shop.example/" | http://shop.example/ | -
"javascript:alert(1)" | javascript:alert(1) | -
"data:text/html,x" | data:text/html,x | -
)links"
