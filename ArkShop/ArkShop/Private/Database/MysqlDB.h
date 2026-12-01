#pragma once

// The bundled mysql++11 wrapper passes size_t lengths to the C API's unsigned long parameters.
#pragma warning(push)
#pragma warning(disable: 4267)
#include <mysql++11.h>
#pragma warning(pop)

#include "IDatabase.h"

/**
 * \brief MySQL / MariaDB backend.
 *
 * Every value goes to the server as a bound parameter of a prepared statement, never as text in the
 * query, so nothing needs escaping. Only the table names (from the config) are part of the query text.
 * Statements are prepared per call: no cached statement can go stale when the connection reconnects.
 */
class MySql : public IDatabase
{
public:
	/**
	 * \param ssl Use TLS when the server supports it; without TLS on the server the connection is plain.
	 * \param ssl_verify Require TLS and verify the server's certificate; the connection fails otherwise.
	 */
	explicit MySql(std::string server, std::string username, std::string password, std::string db_name,
		std::string table_players, const int port, std::string table_log, bool ssl = true, bool ssl_verify = false)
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
			// MariaDB Connector/C: "enforce" asks for TLS, but only fails without it when the certificate
			// must be verified. ssl_verify alone also turns TLS on.
			options.ssl_enforce = ssl || ssl_verify;
			options.ssl_verify_server_cert = ssl_verify;

			bool result = db_.open(options);
			if (!result)
			{
				Log::GetLog()->critical("Failed to open database connection check your settings!");
				if (ssl_verify)
				{
					Log::GetLog()->critical("MysqlSSLVerify is on: the server must support TLS and its certificate must be trusted by this machine.");
				}
				return;
			}

			ready_ = true;

			db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
				"Id INT NOT NULL AUTO_INCREMENT,"
				"EosId VARCHAR(50) NOT NULL,"
				"Kits LONGTEXT NOT NULL,"
				"Points INT DEFAULT 0,"
				"TotalSpent INT DEFAULT 0,"
				"PRIMARY KEY(Id),"
				"UNIQUE INDEX EosId_UNIQUE (EosId ASC));", table_players_));

			db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
				"Id INT NOT NULL AUTO_INCREMENT,"
				"EosId VARCHAR(50) NOT NULL,"
				"ItemName VARCHAR(255) NOT NULL,"
				"ItemAmount INT DEFAULT 1,"
				"TotalPrice INT DEFAULT 0,"
				"ServersId VARCHAR(100) NOT NULL DEFAULT '',"
				"BuyerDate DATETIME DEFAULT CURRENT_TIMESTAMP,"
				"PRIMARY KEY(Id),"
				"INDEX idx_eosid (EosId ASC));", table_log_));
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
			Execute(fmt::format("INSERT INTO {} (EosId, Kits) VALUES (?, '{{}}');", table_players_), eos_id.ToString());
			return true;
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
			int64_t count = 0;
			return QueryValue(count, fmt::format("SELECT count(1) FROM {} WHERE EosId = ?;", table_players_), eos_id.ToString())
				&& count > 0;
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
			std::string kits_config;
			if (!QueryValue(kits_config, fmt::format("SELECT Kits FROM {} WHERE EosId = ?;", table_players_), eos_id.ToString())
				|| kits_config.empty())
			{
				return std::string("{}"); // no row, or an empty value
			}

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
			Execute(fmt::format("UPDATE {} SET Kits = ? WHERE EosId = ?;", table_players_), kits_data, eos_id.ToString());
			return true;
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
			Execute(fmt::format("UPDATE {} SET Kits = '{{}}';", table_players_));
			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetPoints(const FString& eos_id) override
	{
		try
		{
			int points = 0;
			QueryValue(points, fmt::format("SELECT Points FROM {} WHERE EosId = ?;", table_players_), eos_id.ToString());
			return points; // 0 when there is no row
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return 0;
		}
	}

	bool SetPoints(const FString& eos_id, int amount) override
	{
		try
		{
			Execute(fmt::format("UPDATE {} SET Points = ? WHERE EosId = ?;", table_players_), amount, eos_id.ToString());
			return true;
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
			Execute(fmt::format("UPDATE {} SET Points = Points + ? WHERE EosId = ?;", table_players_), amount, eos_id.ToString());
			return true;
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
			const auto changed = Execute(fmt::format("UPDATE {} SET Points = Points - ? WHERE EosId = ? AND Points >= ?;", table_players_),
				amount, eos_id.ToString(), amount);
			if (changed != 1)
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
			Execute(fmt::format("UPDATE {} SET TotalSpent = GREATEST(CAST(TotalSpent AS SIGNED) + ?, 0) WHERE EosId = ?;", table_players_),
				amount, eos_id.ToString());
			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetTotalSpent(const FString& eos_id) override
	{
		try
		{
			int total_spent = 0;
			QueryValue(total_spent, fmt::format("SELECT TotalSpent FROM {} WHERE EosId = ?;", table_players_), eos_id.ToString());
			return total_spent; // 0 when there is no row
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return 0;
		}
	}

	bool DeleteAllPoints() override
	{
		try
		{
			Execute(fmt::format("UPDATE {} SET Points = 0;", table_players_));
			return true;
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
			Execute(fmt::format("INSERT INTO {} (EosId, ItemName, ItemAmount, TotalPrice, ServersId) VALUES (?, ?, ?, ?, ?);", table_log_),
				eos_id.ToString(), item_name, item_amount, total_price, server_id);
			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

private:
	/**
	 * \brief Prepares and runs a statement with the given values bound to its '?' placeholders.
	 *
	 * Throws on any error. Values are bound by reference, so temporaries passed in (eos_id.ToString())
	 * stay alive until the statement has run. Returns the number of rows changed.
	 */
	template <typename... Args>
	unsigned long long Execute(const std::string& sql, const Args&... args)
	{
		daotk::mysql::prepared_stmt stmt(db_, sql);
		if constexpr (sizeof...(Args) > 0)
			stmt.bind_param(args...);

		if (!stmt.execute())
			throw std::runtime_error(stmt.error_message());

		return stmt.affected_rows();
	}

	/**
	 * \brief Prepares and runs a query and reads the first column of its first row into out.
	 *
	 * Throws on any error. Returns false, leaving out unchanged, if the query found no row.
	 */
	template <typename T, typename... Args>
	bool QueryValue(T& out, const std::string& sql, const Args&... args)
	{
		daotk::mysql::prepared_stmt stmt(db_, sql);
		if constexpr (sizeof...(Args) > 0)
			stmt.bind_param(args...);

		if (!stmt.execute())
			throw std::runtime_error(stmt.error_message());

		T value{};
		stmt.bind_result(value);

		if (!stmt.fetch())
		{
			if (stmt.error_code() != 0)
				throw std::runtime_error(stmt.error_message());

			return false; // no row
		}

		out = std::move(value);
		return true;
	}

	daotk::mysql::connection db_;
	bool ready_ = false;
	std::string table_players_;
	std::string table_log_;
};
