# shared-nothing-http-server

Многопоточный HTTP-сервер на C++20. Долгосрок по ЯП, вариант 9 (shared-nothing).

## Сборка и запуск

```
cmake -B build && cmake --build build
./build/server --port 8080 --threads 8
```

## Кто что делает

- Тигран Саркисян — сеть: сокеты, epoll, реакторы
- Егор Крошка — HTTP: парсер, роутинг, хранилище
