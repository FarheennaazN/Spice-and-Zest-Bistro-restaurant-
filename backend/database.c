#include "database.h"
#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sqlite3 *g_db = NULL;

int db_exec(const char *sql) {
    char *err = NULL;
    int rc = sqlite3_exec(g_db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[DB ERROR] %s\nSQL: %s\n", err ? err : "unknown", sql);
        if (err) sqlite3_free(err);
        return -1;
    }
    return 0;
}

int db_begin_tx(void) {
    return db_exec("BEGIN IMMEDIATE TRANSACTION;");
}

int db_commit_tx(void) {
    return db_exec("COMMIT;");
}

int db_rollback_tx(void) {
    return db_exec("ROLLBACK;");
}

static int get_table_count(const char *table_name) {
    char sql[128];
    snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM %s;", table_name);
    sqlite3_stmt *stmt = NULL;
    int count = 0;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    return count;
}

static void seed_default_categories(void) {
    static const struct {
        const char *name;
        const char *icon;
        int sort_order;
    } cats[] = {
        {"Breakfast", "bi-sunrise", 1},
        {"Lunch", "bi-sun", 2},
        {"Dinner", "bi-moon-stars", 3},
        {"Veg Food", "bi-flower1", 4},
        {"Non-Veg Food", "bi-fire", 5},
        {"Fast Food", "bi-lightning-charge", 6},
        {"Pizza", "bi-disc", 7},
        {"Burgers", "bi-layers", 8},
        {"Sandwiches", "bi-layout-split", 9},
        {"Snacks", "bi-basket2", 10},
        {"Fresh Juices", "bi-cup-straw", 11},
        {"Milkshakes", "bi-cup-hot", 12},
        {"Tea and Coffee", "bi-cup", 13},
        {"Cold Drinks", "bi-droplet", 14},
        {"Ice Creams", "bi-snow", 15},
        {"Desserts", "bi-cake2", 16}
    };

    const char *sql =
        "INSERT OR IGNORE INTO categories (name, slug, icon, is_default, sort_order) "
        "VALUES (?, ?, ?, 1, ?);";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return;

    int n = (int)(sizeof(cats) / sizeof(cats[0]));
    for (int i = 0; i < n; i++) {
        char slug[128];
        slugify(cats[i].name, slug, sizeof(slug));
        sqlite3_reset(stmt);
        sqlite3_bind_text(stmt, 1, cats[i].name, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, slug, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, cats[i].icon, -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt, 4, cats[i].sort_order);
        sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
}

static void seed_default_admin_and_restaurant(void) {
    if (get_table_count("admin_users") == 0) {
        char pw_hash[256];
        if (hash_password("Admin@123", pw_hash, sizeof(pw_hash)) == 0) {
            sqlite3_stmt *stmt = NULL;
            const char *sql =
                "INSERT INTO admin_users (name, email, password_hash) VALUES (?, ?, ?);";
            if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
                sqlite3_bind_text(stmt, 1, "Restaurant Owner", -1, SQLITE_STATIC);
                sqlite3_bind_text(stmt, 2, "admin@spicezest.in", -1, SQLITE_STATIC);
                sqlite3_bind_text(stmt, 3, pw_hash, -1, SQLITE_TRANSIENT);
                sqlite3_step(stmt);
                sqlite3_finalize(stmt);
            }
        }
    }

    if (get_table_count("restaurants") == 0) {
        sqlite3_stmt *stmt = NULL;
        const char *sql =
            "INSERT INTO restaurants (owner_id, name, tagline, logo_url, phone, email, address, "
            "upi_id, is_open, opening_hours, tax_rate, delivery_fee, free_delivery_above, "
            "special_offer_title, special_offer_code, special_offer_discount_pct) "
            "VALUES (1, ?, ?, ?, ?, ?, ?, ?, 1, ?, 5.0, 40.0, 499.0, ?, ?, 10.0);";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, "Spice & Zest Bistro", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 2, "Freshly Crafted Indian, Continental & Cold-Pressed Juices", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, "/images/logo.svg", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 4, "+91 98765 43210", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 5, "orders@spicezest.in", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 6, "42 MG Road, Indiranagar, Bengaluru 560038", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 7, "spicezest@okaxis", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 8, "08:00 AM - 11:00 PM", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 9, "Flat 10% OFF on orders above Rs. 299 with code WELCOME10", -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 10, "WELCOME10", -1, SQLITE_STATIC);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
}

static int find_category_id(const char *cat_name) {
    sqlite3_stmt *stmt = NULL;
    int id = 1;
    if (sqlite3_prepare_v2(g_db, "SELECT id FROM categories WHERE name = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cat_name, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            id = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    return id;
}

static void seed_sample_products(void) {
    if (get_table_count("products") > 0) return;

    static const struct {
        const char *cat;
        const char *name;
        const char *desc;
        double price;
        int is_veg;
        int is_featured;
        int stock;
        const char *img;
    } items[] = {
        {"Breakfast", "Masala Dosa Platter", "Crispy fermented rice crepe stuffed with spiced potato masala, coconut chutney & sambar.", 149.0, 1, 1, 35, "/images/food-breakfast.svg"},
        {"Pizza", "Margherita Wood-Fired Pizza", "Hand-tossed sourdough crust topped with San Marzano tomato sauce, fresh mozzarella & basil.", 329.0, 1, 1, 22, "/images/food-pizza.svg"},
        {"Burgers", "Smoky Peri-Peri Chicken Burger", "Flame-grilled chicken fillet, aged cheddar, crisp lettuce & house peri-peri mayo in brioche bun.", 249.0, 0, 1, 28, "/images/food-burger.svg"},
        {"Fresh Juices", "Cold-Pressed Valencia Orange Juice", "100% pure freshly pressed Valencia oranges with zero added sugar or preservatives.", 129.0, 1, 1, 40, "/images/food-juice.svg"},
        {"Milkshakes", "Belgian Dark Chocolate Milkshake", "Rich Belgian cocoa blended with chilled creamy gelato, topped with dark chocolate curls.", 179.0, 1, 0, 30, "/images/food-shake.svg"},
        {"Lunch", "Royal Paneer Butter Masala Bowl", "Charred cottage cheese cubes simmered in velvety tomato-cashew gravy with jeera rice.", 289.0, 1, 1, 25, "/images/food-curry.svg"},
        {"Non-Veg Food", "Hyderabadi Chicken Dum Biryani", "Slow-cooked aromatic basmati rice layered with saffron, mint & tender spiced chicken.", 349.0, 0, 1, 20, "/images/food-biryani.svg"},
        {"Sandwiches", "Pesto Grilled Club Sandwich", "Triple-decker toasted sourdough with basil pesto, grilled veggies, feta & herb aioli.", 199.0, 1, 0, 26, "/images/food-sandwich.svg"},
        {"Snacks", "Crispy Loaded Masala Fries", "Golden skin-on fries tossed in chaat spice, melted cheese drizzle & jalapenos.", 139.0, 1, 0, 45, "/images/food-snacks.svg"},
        {"Tea and Coffee", "Artisan Iced Caramel Cold Brew", "18-hour slow-steeped Arabica cold brew finished with salted caramel cream.", 159.0, 1, 0, 35, "/images/food-coffee.svg"},
        {"Ice Creams", "Madagascar Vanilla & Berry Sundae", "Double scoop Madagascar vanilla bean gelato layered with warm berry compote.", 169.0, 1, 0, 30, "/images/food-dessert.svg"},
        {"Desserts", "Warm Belgian Choco Lava Cake", "Molten dark chocolate center cake served warm with a dusting of powdered sugar.", 189.0, 1, 1, 24, "/images/food-dessert.svg"}
    };

    int n = (int)(sizeof(items) / sizeof(items[0]));
    for (int i = 0; i < n; i++) {
        int cat_id = find_category_id(items[i].cat);
        sqlite3_stmt *stmt = NULL;
        const char *psql =
            "INSERT INTO products (category_id, name, description, price, is_veg, is_featured, is_available, primary_image_url) "
            "VALUES (?, ?, ?, ?, ?, ?, 1, ?);";
        if (sqlite3_prepare_v2(g_db, psql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int(stmt, 1, cat_id);
            sqlite3_bind_text(stmt, 2, items[i].name, -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, items[i].desc, -1, SQLITE_STATIC);
            sqlite3_bind_double(stmt, 4, items[i].price);
            sqlite3_bind_int(stmt, 5, items[i].is_veg);
            sqlite3_bind_int(stmt, 6, items[i].is_featured);
            sqlite3_bind_text(stmt, 7, items[i].img, -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                sqlite3_int64 pid = sqlite3_last_insert_rowid(g_db);
                sqlite3_stmt *istmt = NULL;
                if (sqlite3_prepare_v2(g_db, "INSERT INTO inventory (product_id, stock_qty, reserved_qty, low_stock_threshold) VALUES (?, ?, 0, 5);", -1, &istmt, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(istmt, 1, pid);
                    sqlite3_bind_int(istmt, 2, items[i].stock);
                    sqlite3_step(istmt);
                    sqlite3_finalize(istmt);
                }
                sqlite3_stmt *mstmt = NULL;
                if (sqlite3_prepare_v2(g_db, "INSERT INTO product_images (product_id, image_url, is_primary) VALUES (?, ?, 1);", -1, &mstmt, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(mstmt, 1, pid);
                    sqlite3_bind_text(mstmt, 2, items[i].img, -1, SQLITE_STATIC);
                    sqlite3_step(mstmt);
                    sqlite3_finalize(mstmt);
                }
            }
            sqlite3_finalize(stmt);
        }
    }
}

int db_init(const char *db_path) {
    if (sqlite3_open(db_path, &g_db) != SQLITE_OK) {
        fprintf(stderr, "Cannot open database %s: %s\n", db_path, sqlite3_errmsg(g_db));
        return -1;
    }

    sqlite3_busy_timeout(g_db, 5000);
    db_exec("PRAGMA foreign_keys = ON;");
    db_exec("PRAGMA journal_mode = WAL;");

    const char *schema_sql =
        "CREATE TABLE IF NOT EXISTS admin_users ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  email TEXT UNIQUE NOT NULL,"
        "  password_hash TEXT NOT NULL,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS restaurants ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  owner_id INTEGER NOT NULL REFERENCES admin_users(id) ON DELETE CASCADE,"
        "  name TEXT NOT NULL,"
        "  tagline TEXT,"
        "  logo_url TEXT,"
        "  phone TEXT,"
        "  email TEXT,"
        "  address TEXT,"
        "  upi_id TEXT,"
        "  is_open INTEGER NOT NULL DEFAULT 1,"
        "  opening_hours TEXT DEFAULT '08:00 AM - 11:00 PM',"
        "  tax_rate REAL NOT NULL DEFAULT 5.0,"
        "  delivery_fee REAL NOT NULL DEFAULT 40.0,"
        "  free_delivery_above REAL NOT NULL DEFAULT 499.0,"
        "  special_offer_title TEXT,"
        "  special_offer_code TEXT,"
        "  special_offer_discount_pct REAL DEFAULT 10.0,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS customers ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  email TEXT UNIQUE NOT NULL,"
        "  mobile TEXT NOT NULL,"
        "  password_hash TEXT NOT NULL,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS sessions ("
        "  token TEXT PRIMARY KEY,"
        "  user_id INTEGER NOT NULL,"
        "  role TEXT NOT NULL CHECK(role IN ('admin','customer')),"
        "  user_name TEXT NOT NULL,"
        "  user_email TEXT NOT NULL,"
        "  expires_at INTEGER NOT NULL,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS categories ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT UNIQUE NOT NULL,"
        "  slug TEXT UNIQUE NOT NULL,"
        "  icon TEXT DEFAULT 'bi-tag',"
        "  is_default INTEGER NOT NULL DEFAULT 0,"
        "  sort_order INTEGER NOT NULL DEFAULT 100,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS products ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  category_id INTEGER NOT NULL REFERENCES categories(id),"
        "  name TEXT NOT NULL,"
        "  description TEXT,"
        "  price REAL NOT NULL CHECK(price >= 0),"
        "  is_veg INTEGER NOT NULL DEFAULT 1,"
        "  is_featured INTEGER NOT NULL DEFAULT 0,"
        "  is_available INTEGER NOT NULL DEFAULT 1,"
        "  primary_image_url TEXT,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS product_images ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  product_id INTEGER NOT NULL REFERENCES products(id) ON DELETE CASCADE,"
        "  image_url TEXT NOT NULL,"
        "  is_primary INTEGER NOT NULL DEFAULT 1,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS inventory ("
        "  product_id INTEGER PRIMARY KEY REFERENCES products(id) ON DELETE CASCADE,"
        "  stock_qty INTEGER NOT NULL DEFAULT 0 CHECK(stock_qty >= 0),"
        "  reserved_qty INTEGER NOT NULL DEFAULT 0,"
        "  low_stock_threshold INTEGER NOT NULL DEFAULT 5,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS shopping_carts ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  cart_key TEXT NOT NULL,"
        "  customer_id INTEGER REFERENCES customers(id) ON DELETE CASCADE,"
        "  product_id INTEGER NOT NULL REFERENCES products(id) ON DELETE CASCADE,"
        "  quantity INTEGER NOT NULL CHECK(quantity > 0),"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  UNIQUE(cart_key, product_id)"
        ");"

        "CREATE TABLE IF NOT EXISTS orders ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  order_code TEXT UNIQUE NOT NULL,"
        "  customer_id INTEGER REFERENCES customers(id),"
        "  customer_name TEXT NOT NULL,"
        "  customer_mobile TEXT NOT NULL,"
        "  order_type TEXT NOT NULL CHECK(order_type IN ('Dine-In','Takeaway','Delivery')),"
        "  table_or_address TEXT,"
        "  notes TEXT,"
        "  coupon_code TEXT,"
        "  subtotal REAL NOT NULL,"
        "  tax_amount REAL NOT NULL,"
        "  delivery_charge REAL NOT NULL DEFAULT 0,"
        "  discount_amount REAL NOT NULL DEFAULT 0,"
        "  total_amount REAL NOT NULL,"
        "  status TEXT NOT NULL DEFAULT 'Pending' CHECK(status IN ('Pending','Accepted','Preparing','Ready','Completed','Cancelled')),"
        "  payment_method TEXT NOT NULL DEFAULT 'Pending' CHECK(payment_method IN ('Pending','UPI','Offline')),"
        "  payment_status TEXT NOT NULL DEFAULT 'Pending' CHECK(payment_status IN ('Pending','Paid','Failed','Refunded')),"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS order_items ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  order_id INTEGER NOT NULL REFERENCES orders(id) ON DELETE CASCADE,"
        "  product_id INTEGER REFERENCES products(id) ON DELETE SET NULL,"
        "  product_name TEXT NOT NULL,"
        "  unit_price REAL NOT NULL,"
        "  quantity INTEGER NOT NULL CHECK(quantity > 0),"
        "  line_total REAL NOT NULL"
        ");"

        "CREATE TABLE IF NOT EXISTS bills ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  bill_number TEXT UNIQUE NOT NULL,"
        "  order_id INTEGER UNIQUE NOT NULL REFERENCES orders(id) ON DELETE CASCADE,"
        "  restaurant_name TEXT NOT NULL,"
        "  restaurant_contact TEXT NOT NULL,"
        "  customer_name TEXT NOT NULL,"
        "  customer_mobile TEXT NOT NULL,"
        "  subtotal REAL NOT NULL,"
        "  tax_amount REAL NOT NULL,"
        "  delivery_charge REAL NOT NULL,"
        "  discount_amount REAL NOT NULL,"
        "  final_amount REAL NOT NULL,"
        "  generated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS payment_transactions ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  order_id INTEGER NOT NULL REFERENCES orders(id) ON DELETE CASCADE,"
        "  transaction_ref TEXT UNIQUE NOT NULL,"
        "  gateway_provider TEXT NOT NULL,"
        "  gateway_order_id TEXT,"
        "  gateway_payment_id TEXT,"
        "  gateway_signature TEXT,"
        "  payment_method TEXT NOT NULL CHECK(payment_method IN ('UPI','Offline')),"
        "  amount REAL NOT NULL,"
        "  upi_uri TEXT,"
        "  status TEXT NOT NULL DEFAULT 'Pending' CHECK(status IN ('Pending','Paid','Failed','Refunded')),"
        "  verified_by TEXT,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS ngos ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  contact_person TEXT NOT NULL,"
        "  phone TEXT NOT NULL,"
        "  email TEXT NOT NULL,"
        "  area TEXT NOT NULL,"
        "  distance_km REAL NOT NULL DEFAULT 0 CHECK(distance_km >= 0),"
        "  pickup_open_time TEXT NOT NULL DEFAULT '08:00',"
        "  pickup_close_time TEXT NOT NULL DEFAULT '22:00',"
        "  pickup_hours TEXT NOT NULL DEFAULT '08:00 - 22:00',"
        "  is_verified INTEGER NOT NULL DEFAULT 1,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS donations ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  donation_code TEXT UNIQUE NOT NULL,"
        "  food_items TEXT NOT NULL,"
        "  servings_count INTEGER NOT NULL CHECK(servings_count > 0),"
        "  diet_type TEXT NOT NULL CHECK(diet_type IN ('Veg','Non-Veg','Mixed')),"
        "  cooked_at TEXT NOT NULL,"
        "  cooked_ts INTEGER NOT NULL,"
        "  pickup_deadline TEXT NOT NULL,"
        "  deadline_ts INTEGER NOT NULL,"
        "  max_distance_km REAL NOT NULL DEFAULT 15.0,"
        "  safety_confirmed INTEGER NOT NULL DEFAULT 0 CHECK(safety_confirmed = 1),"
        "  status TEXT NOT NULL DEFAULT 'Sent' CHECK(status IN ('Sent','Accepted','Picked Up','Expired')),"
        "  accepted_ngo_id INTEGER REFERENCES ngos(id) ON DELETE SET NULL,"
        "  accepted_ngo_name TEXT,"
        "  accepted_ngo_contact TEXT,"
        "  accepted_ngo_phone TEXT,"
        "  accepted_ngo_email TEXT,"
        "  notified_count INTEGER NOT NULL DEFAULT 0,"
        "  emailed_count INTEGER NOT NULL DEFAULT 0,"
        "  created_by_admin_id INTEGER REFERENCES admin_users(id) ON DELETE SET NULL,"
        "  accepted_at DATETIME,"
        "  picked_up_at DATETIME,"
        "  created_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  updated_at DATETIME DEFAULT CURRENT_TIMESTAMP"
        ");"

        "CREATE TABLE IF NOT EXISTS donation_notifications ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  donation_id INTEGER NOT NULL REFERENCES donations(id) ON DELETE CASCADE,"
        "  ngo_id INTEGER REFERENCES ngos(id) ON DELETE SET NULL,"
        "  ngo_name TEXT NOT NULL,"
        "  ngo_email TEXT NOT NULL,"
        "  distance_km REAL NOT NULL,"
        "  accept_token TEXT UNIQUE NOT NULL,"
        "  email_status TEXT NOT NULL DEFAULT 'Pending',"
        "  email_detail TEXT,"
        "  response_status TEXT NOT NULL DEFAULT 'Pending',"
        "  sent_at DATETIME DEFAULT CURRENT_TIMESTAMP,"
        "  responded_at DATETIME"
        ");";

    if (db_exec(schema_sql) != 0) return -1;

    seed_default_categories();
    seed_default_admin_and_restaurant();
    seed_sample_products();

    return 0;
}

void db_close(void) {
    if (g_db) {
        sqlite3_close(g_db);
        g_db = NULL;
    }
}
