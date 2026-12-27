# Spice & Zest Bistro — Full-Stack Restaurant Food Ordering & Management Website

A complete full-stack restaurant food ordering and management platform built with **C (Mongoose HTTP/WebSocket + SQLite C API)** as the sole backend, **SQLite** as the relational database, and **HTML5 / CSS3 / JavaScript / Bootstrap 5** as the responsive frontend.

---

## Key Features

- **100% C Backend**: All REST APIs, authentication, PBKDF2-HMAC-SHA256 password hashing, session management, SQLite prepared statements, cart math, atomic inventory deduction, pure C PDF 1.4 invoice generation, and SVG UPI QR generation run natively in C.
- **Customer Website (`index.html`, `menu.html`, `cart.html`, `checkout.html`, `bill.html`)**:
  - Restaurant branding, logo, live Open/Closed status, special offers, and Veg/Non-Veg FSSAI indicators.
  - **HTML5 Drag-and-Drop Food Ordering**: Drag food cards directly into the highlighted Shopping Cart Drop Zone (`"Drop your food item here"`), bounce animation on drop, automatic quantity increment, plus mobile-friendly `+ Add` buttons and sticky bottom cart bar.
  - 16 built-in categories (Breakfast, Lunch, Dinner, Veg Food, Non-Veg Food, Fast Food, Pizza, Burgers, Sandwiches, Snacks, Fresh Juices, Milkshakes, Tea and Coffee, Cold Drinks, Ice Creams, Desserts) + admin-created custom categories.
  - Live Order Tracking (`Pending → Accepted → Preparing → Ready → Completed / Cancelled`) over WebSocket + polling.
  - **REQUEST BILL**: View itemized bill, Print Bill, and Download real PDF (`GET /api/bills/{order_id}/pdf`).
  - **UPI & Offline Payments**: Real scannable UPI QR code (`upi://pay?...`) with cryptographic HMAC-SHA256 gateway verification (`POST /api/payments/verify`), plus Offline Cash/Counter payment confirmed by admin.
- **Restaurant Admin Dashboard (`admin.html`)**:
  - Secure admin registration & login.
  - Device image upload (`POST /api/upload` with magic-byte validation for PNG/JPG/WEBP/GIF/SVG).
  - Add/Edit/Delete food products, toggle Available / Out of Stock, and manage stock quantities.
  - Create custom food categories.
  - Real-time incoming orders via WebSocket (`WS /ws`) without refreshing.
  - Accept/Reject/Prepare/Ready/Complete orders & Confirm Offline Payments.
  - Daily sales reports, top-selling items, and CSV export.

---

## Project Structure

```text
restaurant_project/
├── backend/
│   ├── main.c, server.c, server.h
│   ├── database.c, database.h
│   ├── crypto_util.c, crypto_util.h
│   ├── auth.c, categories.c, products.c, inventory.c
│   ├── cart.c, orders.c, billing.c, payments.c, admin.c
│   ├── Makefile
│   └── third_party/ (mongoose, sqlite3, cJSON, qrcodegen)
├── frontend/
│   ├── index.html, menu.html, cart.html, checkout.html
│   ├── bill.html, login.html, register.html, admin.html
│   ├── css/style.css
│   ├── js/ (api.js, app.js, menu.js, cart.js, checkout.js, bill.js, admin.js)
│   └── images/
├── database/restaurant.db
├── uploads/food/
├── config/config.env.example
├── Dockerfile
├── render.yaml
└── requirements.txt
```

---

## Building & Running Locally

### Windows (MinGW GCC)
```powershell
cd backend
mingw32-make
cd ..
.\backend\restaurant_server.exe
```

### Linux / macOS
```bash
cd backend
make
cd ..
./backend/restaurant_server
```

Open in browser:
- **Customer Website**: `http://localhost:8080/index.html`
- **Admin Dashboard**: `http://localhost:8080/admin.html`

> **Initial Seeded Admin Account** (created on first run if `admin_users` is empty — change or register a new owner via `/register.html`):
> - Email: `admin@spicezest.in`
> - Password: `Admin@123`

---

## REST API Reference

- **Auth**: `POST /api/register`, `POST /api/login`, `POST /api/logout`, `GET /api/me`
- **Restaurant**: `GET /api/restaurant`, `PUT /api/admin/restaurant`
- **Categories**: `GET /api/categories`, `POST /api/categories`
- **Products & Upload**: `GET /api/products`, `GET /api/products/{id}`, `POST /api/products`, `PUT /api/products/{id}`, `DELETE /api/products/{id}`, `POST /api/upload`
- **Inventory**: `GET /api/inventory`, `PUT /api/inventory/{product_id}`
- **Cart**: `GET /api/cart`, `POST /api/cart/add`, `PUT /api/cart/update`, `DELETE /api/cart/remove`, `DELETE /api/cart`
- **Orders**: `POST /api/orders`, `GET /api/orders`, `GET /api/orders/{id}`, `PUT /api/orders/{id}/status`
- **Bills**: `GET /api/bills/{order_id}`, `GET /api/bills/{order_id}/pdf`
- **Payments**: `POST /api/payments/create`, `POST /api/payments/sandbox-gateway-approve`, `POST /api/payments/verify`, `POST /api/payments/confirm-offline`, `GET /api/payments/{order_id}`, `GET /api/payments/qr/{tx_ref}`
- **Admin Reports**: `GET /api/admin/stats`, `GET /api/admin/reports`, `GET /api/admin/reports?format=csv`
- **Donate Leftover Food**: `GET/POST /api/admin/ngos`, `PUT/DELETE /api/admin/ngos/{id}`, `GET/POST /api/admin/donations`, `PUT /api/admin/donations/{id}/status`, `GET/POST /api/donations/claim`
- **WebSocket**: `WS /ws`

---

## Deployment on Render (Docker Runtime)

Render supports native C servers via its **Docker** runtime (`Dockerfile` + `render.yaml` included):
1. Push this repository to GitHub.
2. On Render, select **New → Blueprint** (or **New → Web Service → Docker**).
3. Note that Render's **Starter** (paid) plan is required for **Persistent Disks** (`/app/data`) to persist `restaurant.db` and `/uploads/food` across restarts.
4. Set `GATEWAY_SECRET` (auto-generated by `render.yaml`) and optionally `RAZORPAY_KEY_ID` / `RAZORPAY_KEY_SECRET` in Render Environment Variables.
