#pragma once

#include <mysql++11.h>

#include "IDatabase.h"

class MySql : public IDatabase
{
public:
	explicit MySql(std::string server, std::string username, std::string password, std::string db_name, std::string table_players, const int port, std::string table_log)
		: table_players_(move(table_players)), table_log_(move(table_log))
	{
		try
		{
			daotk::mysql::connect_options options;
			options.server = move(server);
			options.username = move(username);
			options.password = move(password);
			options.dbname = move(db_name);
			options.autoreconnect = true;
			options.timeout = 30;
			options.port = port;
			options.ssl_enforce = true;
			options.ssl_verify_server_cert = false;

			bool result = db_.open(options);
			if (!result)
			{
				Log::GetLog()->critical("Failed to open database connection check your settings!");
				return;
			}

			ready_ = true;

			result = db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
				"Id INT NOT NULL AUTO_INCREMENT,"
				"EosId VARCHAR(50) NOT NULL,"
				"Kits LONGTEXT NOT NULL,"
				"Points INT DEFAULT 0,"
				"TotalSpent INT DEFAULT 0,"
				"PRIMARY KEY(Id),"
				"UNIQUE INDEX EosId_UNIQUE (EosId ASC));", table_players_));

			if (!result)
			{
				Log::GetLog()->critical("({} {}) Failed to create table!", __FILE__, __FUNCTION__);
			}

			result = db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
				"Id INT NOT NULL AUTO_INCREMENT,"
				"EosId VARCHAR(50) NOT NULL,"
				"ItemName VARCHAR(255) NOT NULL,"
				"ItemAmount INT DEFAULT 1,"
				"TotalPrice INT DEFAULT 0,"
				"ServersId VARCHAR(100) NOT NULL DEFAULT '',"
				"BuyerDate DATETIME DEFAULT CURRENT_TIMESTAMP,"
				"PRIMARY KEY(Id),"
				"INDEX idx_eosid (EosId ASC));", table_log_));

			if (!result)
			{
				Log::GetLog()->critical("({} {}) Failed to create log transactions table!", __FILE__, __FUNCTION__);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}
	}

	bool IsReady() const override
	{
		return ready_;
	}

	bool TryAddNewPlayer(const FString& eos_id) override
	{
		try
		{
			return db_.query(fmt::format("INSERT INTO {} (EosId, Kits) VALUES ('{}', '{{}}')", table_players_, Esc(eos_id.ToString())));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool IsPlayerExists(const FString& eos_id) override
	{
		try
		{
			auto result = db_.query(fmt::format("SELECT count(1) FROM {} WHERE EosId = '{}';", table_players_, Esc(eos_id.ToString())));

			int count = 0;
			return result.get_value(count) && count > 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	std::optional<std::string> GetPlayerKits(const FString& eos_id) override
	{
		try
		{
			auto result = db_.query(fmt::format("SELECT Kits FROM {} WHERE EosId = '{}';", table_players_, Esc(eos_id.ToString())));

			// get_value leaves kits_config untouched when there is no row or the value is empty
			std::string kits_config = "{}";
			result.get_value(kits_config);
			return kits_config;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return std::nullopt;
		}
	}

	bool UpdatePlayerKits(const FString& eos_id, const std::string& kits_data) override
	{
		try
		{
			return db_.query(fmt::format("UPDATE {} SET Kits = '{}' WHERE EosId = '{}';", table_players_, Esc(kits_data), Esc(eos_id.ToString())));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool DeleteAllKits() override
	{
		try
		{
			return db_.query(fmt::format("UPDATE {} SET Kits = '{{}}';", table_players_));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetPoints(const FString& eos_id) override
	{
		int points = 0;

		try
		{
			auto result = db_.query(fmt::format("SELECT Points FROM {} WHERE EosId = '{}';", table_players_, Esc(eos_id.ToString())));

			// The templated get_value<int>() returns an uninitialised int when there is no row.
			// This overload returns false instead and leaves the value at 0.
			if (!result.get_value(points))
				points = 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool SetPoints(const FString& eos_id, int amount) override
	{
		try
		{
			return db_.query(fmt::format("UPDATE {} SET Points = {} WHERE EosId = '{}';", table_players_, amount, Esc(eos_id.ToString())));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool AddPoints(const FString& eos_id, int amount) override
	{
		if (amount < 0)
			return false;

		try
		{
			return db_.query(fmt::format("UPDATE {} SET Points = Points + {} WHERE EosId = '{}';", table_players_, amount, Esc(eos_id.ToString())));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool SpendPoints(const FString& eos_id, int amount) override
	{
		if (amount < 0)
			return false;

		try
		{
			// One statement checks and takes the points, so two servers (or a purchase and a trade)
			// spending at the same time can't both pass a separate balance check and go negative
			auto result = db_.query(fmt::format("UPDATE {} SET Points = Points - {} WHERE EosId = '{}' AND Points >= {};",
				table_players_, amount, Esc(eos_id.ToString()), amount));
			if (db_.affected_rows() != 1)
				return false; // not enough points, or no such player

			// Counted only once the points were actually taken
			AddTotalSpent(eos_id, amount);
			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	/**
	 * \brief Adds to TotalSpent. A negative amount takes a refund off; never below 0.
	 */
	bool AddTotalSpent(const FString& eos_id, int amount) override
	{
		try
		{
			return db_.query(fmt::format("UPDATE {} SET TotalSpent = GREATEST(CAST(TotalSpent AS SIGNED) + ({}), 0) WHERE EosId = '{}';", table_players_, amount, Esc(eos_id.ToString())));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetTotalSpent(const FString& eos_id) override
	{
		int points = 0;

		try
		{
			auto result = db_.query(fmt::format("SELECT TotalSpent FROM {} WHERE EosId = '{}';", table_players_, Esc(eos_id.ToString())));

			// The templated get_value<int>() returns an uninitialised int when there is no row.
			// This overload returns false instead and leaves the value at 0.
			if (!result.get_value(points))
				points = 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool DeleteAllPoints() override
	{
		try
		{
			return db_.query(fmt::format("UPDATE {} SET Points = 0;", table_players_));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool LogTransaction(const FString& eos_id, const std::string& item_name, int item_amount, int total_price, const std::string& server_id)
	{
		try
		{
			return db_.query(fmt::format(
				"INSERT INTO {} (EosId, ItemName, ItemAmount, TotalPrice, ServersId) VALUES ('{}', '{}', {}, {}, '{}');",
				table_log_, Esc(eos_id.ToString()), Esc(item_name), item_amount, total_price, Esc(server_id)));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

private:
	/**
	 * \brief Escapes a value for use inside '...' in a query.
	 *
	 * Uses the connector's mysql_real_escape_string, which follows the connection's character set and,
	 * on MariaDB Connector/C, the server's NO_BACKSLASH_ESCAPES mode (quotes are doubled instead of
	 * backslash-escaped), so the result is right for MariaDB and MySQL servers in either mode.
	 */
	std::string Esc(const std::string& in) const
	{
		if (MYSQL* conn = db_.get_raw_connection())
		{
			std::string out(in.size() * 2 + 1, '\0');
			const unsigned long len = mysql_real_escape_string(conn, out.data(), in.c_str(), static_cast<unsigned long>(in.size()));
			if (len != static_cast<unsigned long>(-1))
			{
				out.resize(len);
				return out;
			}

			// Only MySQL 8+ client libraries refuse, and only when the server runs with NO_BACKSLASH_ESCAPES.
			// In that mode backslashes are literal and a quote is escaped by doubling it.
			std::string doubled;
			doubled.reserve(in.size() + 8);
			for (const char c : in)
			{
				doubled += c;
				if (c == '\'')
					doubled += c;
			}
			return doubled;
		}

		// No connection, so the query fails anyway; escape for the default mode
		std::string out;
		out.reserve(in.size() + 8);
		for (const char c : in)
		{
			switch (c)
			{
			case '\0': out += "\\0"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\\': out += "\\\\"; break;
			case '\'': out += "\\'"; break;
			case '"': out += "\\\""; break;
			case '\x1a': out += "\\Z"; break;
			default: out += c;
			}
		}
		return out;
	}

	daotk::mysql::connection db_;
	bool ready_ = false;
	std::string table_players_;
	std::string table_log_;
};